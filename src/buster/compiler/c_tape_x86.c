// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's values and its x86-64 emitters (#3743). Included by c_tape_cc.c.
//
// Layout:
//   TapeValue, TapeOp, TapeCC             an expression's operand and operator records, the generator's state
//   tape_x_*                              one instruction each, written straight into the code buffer
//   tape_cc_jump_*, tape_cc_patch_chain   forward jumps as chains threaded through their own rel32 fields
//   tape_cc_gp_alloc, tape_cc_spill_*     the temporaries' registers
//
// An instruction is assembled with unconditional byte stores and conditional advances, so an emitter has no
// data-dependent branch but the operand kind's. Offsets in .text are 32 bits; a chain's end is offset 0, where no
// rel32 field can be.

#ifndef BUSTER_C_TAPE_X86_C
#define BUSTER_C_TAPE_X86_C

#include "buster/compiler/c_tape.h"
#include "buster/compiler/c_tape_elf.c"

// ---------------------------------------------------------------------------------------------------------------------
// Types. A handle's low three bits count pointers over its base, an index into TapeCC.types; the first indices
// are the basic types. Each qualifier pair belongs to the base or one of its first two pointer levels.

#define BUSTER_TAPE_TYPE_DEPTH 7u
#define BUSTER_TAPE_TYPE_CONST 8u
#define BUSTER_TAPE_TYPE_VOLATILE 16u
#define BUSTER_TAPE_TYPE_BASE_QUALIFIERS (BUSTER_TAPE_TYPE_CONST | BUSTER_TAPE_TYPE_VOLATILE)
#define BUSTER_TAPE_TYPE_QUALIFIED_DEPTH 2u
#define BUSTER_TAPE_TYPE_SHIFT (5u + 2u * BUSTER_TAPE_TYPE_QUALIFIED_DEPTH)
#define BUSTER_TAPE_TYPE_DECORATION ((1u << BUSTER_TAPE_TYPE_SHIFT) - 1u)
#define BUSTER_TAPE_TYPE_QUALIFIERS (BUSTER_TAPE_TYPE_DECORATION & ~BUSTER_TAPE_TYPE_DEPTH)
#define BUSTER_TAPE_QUALIFIER_CONST 1u
#define BUSTER_TAPE_QUALIFIER_VOLATILE 2u
#define BUSTER_TAPE_QUALIFIER_RESTRICT 4u
#define BUSTER_TAPE_TYPE(base) ((uint32_t)(base) << BUSTER_TAPE_TYPE_SHIFT)
// The volatile bit of each level a handle qualifies (the base's and its first two pointers'): a handle without any is no
// volatile object's, the one test before tape_cc_own_qualifiers asks which level is its own (#4196).
#define BUSTER_TAPE_TYPE_VOLATILES (BUSTER_TAPE_TYPE_VOLATILE * 0x15u)
_Static_assert(BUSTER_TAPE_TYPE_VOLATILES == ((BUSTER_TAPE_QUALIFIER_VOLATILE << 3) | (BUSTER_TAPE_QUALIFIER_VOLATILE << 5) | (BUSTER_TAPE_QUALIFIER_VOLATILE << 7)),
               "a volatile bit at each qualified level's shift");

// The types' table, and its top BUSTER_TAPE_ENUM_TYPES entries, which are enums' (#3820): each enum's type is a copy of
// its integer type there, its `inner` that type, and its enumerators' type a copy of int's, `inner` int's; both have
// the enum's identity (`count`, the enumerators' entry). Every operation goes by the class, as on the integer type; a
// handle from BUSTER_TAPE_ENUM_HANDLE up is an enum's (or a pointer to one), one compare for the checks that ask.
#define BUSTER_TAPE_TYPES_MAX (UINT32_C(1) << 21)
#define BUSTER_TAPE_ENUM_TYPES (UINT32_C(1) << 12)
#define BUSTER_TAPE_ENUM_FIRST (BUSTER_TAPE_TYPES_MAX - BUSTER_TAPE_ENUM_TYPES)
#define BUSTER_TAPE_ENUM_HANDLE BUSTER_TAPE_TYPE(BUSTER_TAPE_ENUM_FIRST)
// The bits every enum's handle has, and no other's: two handles are enums' where their `and` has them all.
#define BUSTER_TAPE_ENUM_BITS BUSTER_TAPE_ENUM_HANDLE
#define BUSTER_TAPE_ENUM_VALUES (UINT32_C(1) << 20)

typedef enum TapeBasic
{
    TAPE_BASIC_VOID,
    TAPE_BASIC_BOOL,
    TAPE_BASIC_CHAR,
    TAPE_BASIC_SCHAR,
    TAPE_BASIC_UCHAR,
    TAPE_BASIC_SHORT,
    TAPE_BASIC_USHORT,
    TAPE_BASIC_INT,
    TAPE_BASIC_UINT,
    TAPE_BASIC_LONG,
    TAPE_BASIC_ULONG,
    TAPE_BASIC_LLONG,
    TAPE_BASIC_ULLONG,
    TAPE_BASIC_FLOAT,
    TAPE_BASIC_DOUBLE,
    TAPE_BASIC_LDOUBLE,
    TAPE_BASIC_UNSUPPORTED,    // __float128, whose size and alignment are known but whose values leave the path
    TAPE_BASIC_INT128,
    TAPE_BASIC_UINT128,
    TAPE_BASIC_FLOAT128,       // __float128: IEEE binary128, its values objects of 16 bytes (c_tape_f128.c, #4246)
    TAPE_BASIC_CFLOAT,
    TAPE_BASIC_CDOUBLE,
    TAPE_BASIC_CLDOUBLE,
    TAPE_BASIC_UNKNOWN_LAYOUT, // integer _Complex, _Atomic, _Float16 or __bf16: layout needs the full pipeline
    TAPE_BASIC_VA_TAG,         // the record of __builtin_va_list's one element
    TAPE_BASIC_VA_LIST,        // __builtin_va_list: an array of one of them
    TAPE_BASIC_COUNT
} TapeBasic;

#define BUSTER_TAPE_T_VOID BUSTER_TAPE_TYPE(TAPE_BASIC_VOID)
#define BUSTER_TAPE_T_BOOL BUSTER_TAPE_TYPE(TAPE_BASIC_BOOL)
#define BUSTER_TAPE_T_CHAR BUSTER_TAPE_TYPE(TAPE_BASIC_CHAR)
#define BUSTER_TAPE_T_INT BUSTER_TAPE_TYPE(TAPE_BASIC_INT)
#define BUSTER_TAPE_T_UINT BUSTER_TAPE_TYPE(TAPE_BASIC_UINT)
#define BUSTER_TAPE_T_LONG BUSTER_TAPE_TYPE(TAPE_BASIC_LONG)
#define BUSTER_TAPE_T_ULONG BUSTER_TAPE_TYPE(TAPE_BASIC_ULONG)
#define BUSTER_TAPE_T_LLONG BUSTER_TAPE_TYPE(TAPE_BASIC_LLONG)
#define BUSTER_TAPE_T_ULLONG BUSTER_TAPE_TYPE(TAPE_BASIC_ULLONG)
#define BUSTER_TAPE_T_FLOAT BUSTER_TAPE_TYPE(TAPE_BASIC_FLOAT)
#define BUSTER_TAPE_T_DOUBLE BUSTER_TAPE_TYPE(TAPE_BASIC_DOUBLE)
#define BUSTER_TAPE_T_LDOUBLE BUSTER_TAPE_TYPE(TAPE_BASIC_LDOUBLE)
#define BUSTER_TAPE_T_UNSUPPORTED BUSTER_TAPE_TYPE(TAPE_BASIC_UNSUPPORTED)
#define BUSTER_TAPE_T_UNKNOWN_LAYOUT BUSTER_TAPE_TYPE(TAPE_BASIC_UNKNOWN_LAYOUT)
#define BUSTER_TAPE_T_INT128 BUSTER_TAPE_TYPE(TAPE_BASIC_INT128)
#define BUSTER_TAPE_T_UINT128 BUSTER_TAPE_TYPE(TAPE_BASIC_UINT128)
#define BUSTER_TAPE_T_FLOAT128 BUSTER_TAPE_TYPE(TAPE_BASIC_FLOAT128)
#define BUSTER_TAPE_T_CFLOAT BUSTER_TAPE_TYPE(TAPE_BASIC_CFLOAT)
#define BUSTER_TAPE_T_CDOUBLE BUSTER_TAPE_TYPE(TAPE_BASIC_CDOUBLE)
#define BUSTER_TAPE_T_CLDOUBLE BUSTER_TAPE_TYPE(TAPE_BASIC_CLDOUBLE)
#define BUSTER_TAPE_CLASSES_WIDE128 (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I128) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U128))
#define BUSTER_TAPE_CLASSES_COMPLEX (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_CF32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_CF64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_CF80))
#define BUSTER_TAPE_T_VA_LIST BUSTER_TAPE_TYPE(TAPE_BASIC_VA_LIST)

// What code a value of a type needs: its width, its signedness, where it lives.
typedef enum TapeClass
{
    TAPE_CLASS_VOID,
    TAPE_CLASS_I8,
    TAPE_CLASS_U8,
    TAPE_CLASS_I16,
    TAPE_CLASS_U16,
    TAPE_CLASS_I32,
    TAPE_CLASS_U32,
    TAPE_CLASS_I64,
    TAPE_CLASS_U64,
    TAPE_CLASS_PTR,
    TAPE_CLASS_BOOL,
    TAPE_CLASS_F32,
    TAPE_CLASS_F64,
    TAPE_CLASS_F80,
    TAPE_CLASS_RECORD,
    TAPE_CLASS_ARRAY,
    TAPE_CLASS_FUNCTION,
    TAPE_CLASS_BITFIELD,
    TAPE_CLASS_UNSUPPORTED,
    TAPE_CLASS_I128,           // 128-bit integers: an object of 16 bytes, or a 64-bit value extended (c_tape_values.c)
    TAPE_CLASS_U128,
    TAPE_CLASS_F128,           // __float128: an object of 16 bytes or a constant of the pool (c_tape_f128.c, #4246)
    TAPE_CLASS_CF32,           // float _Complex: 8 bytes (re, im), align 4 (c_tape_complex.c)
    TAPE_CLASS_CF64,           // double _Complex: 16 bytes (re, im), align 8
    TAPE_CLASS_CF80,           // long double _Complex: 32 bytes (re, im), align 16
    TAPE_CLASS_BITINT,         // _BitInt(N) of N to 128 bits: its type's size, an integer's of 1 to 16 bytes, its value
                               // the low N bits extended by its signedness (c_tape_bitint.c, #4252); no class table
                               // holds it, and an operation that doesn't name it leaves
    TAPE_CLASS_HALF,           // _Float16 or __bf16 (#4252): 2 bytes moved as their bits alone (a general register's 16),
                               // as BITINT in no class set; c_tape_atomic.c's builtins are its only operations
    TAPE_CLASS_COUNT
} TapeClass;

#define BUSTER_TAPE_CLASS_BIT(c) (1u << (c))
#define BUSTER_TAPE_CLASSES_INTEGER (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I16) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U16) | \
                                     BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U64) | \
                                     BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL))
#define BUSTER_TAPE_CLASSES_GP (BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR))
#define BUSTER_TAPE_CLASSES_FLOAT (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F64))
#define BUSTER_TAPE_CLASSES_SCALAR (BUSTER_TAPE_CLASSES_GP | BUSTER_TAPE_CLASSES_FLOAT)
// The arithmetic classes a register holds, and with long double (an object or a constant: c_tape_f80.c) and the
// 128-bit integers (tape_cc_wide_to_flags, #3820) every class a condition tests.
#define BUSTER_TAPE_CLASSES_ARITHMETIC (BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT)
#define BUSTER_TAPE_CLASSES_TRUTH (BUSTER_TAPE_CLASSES_SCALAR | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128) | BUSTER_TAPE_CLASSES_COMPLEX)
#define BUSTER_TAPE_CLASSES_WIDE (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR))
#define BUSTER_TAPE_CLASSES_SIGNED (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I16) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I64))
#define BUSTER_TAPE_CLASSES_NARROW (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I16) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U16) | \
                                    BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL))

static inline bool tape_class_in(uint32_t cls, uint32_t set)
{
    return ((set >> cls) & 1u) != 0;
}

static const uint8_t tape_class_sizes[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_VOID] = 1,
    [TAPE_CLASS_I8] = 1,
    [TAPE_CLASS_U8] = 1,
    [TAPE_CLASS_I16] = 2,
    [TAPE_CLASS_U16] = 2,
    [TAPE_CLASS_I32] = 4,
    [TAPE_CLASS_U32] = 4,
    [TAPE_CLASS_I64] = 8,
    [TAPE_CLASS_U64] = 8,
    [TAPE_CLASS_PTR] = 8,
    [TAPE_CLASS_BOOL] = 1,
    [TAPE_CLASS_F32] = 4,
    [TAPE_CLASS_F64] = 8,
    [TAPE_CLASS_F80] = 16,
    [TAPE_CLASS_I128] = 16,
    [TAPE_CLASS_U128] = 16,
    [TAPE_CLASS_F128] = 16,
    [TAPE_CLASS_CF32] = 8,
    [TAPE_CLASS_CF64] = 16,
    [TAPE_CLASS_CF80] = 32,
    [TAPE_CLASS_HALF] = 2,
};

typedef enum TapeTypeKind
{
    TAPE_TYPE_BASIC,
    TAPE_TYPE_STRUCT,
    TAPE_TYPE_UNION,
    TAPE_TYPE_ARRAY,
    TAPE_TYPE_FUNCTION,
    TAPE_TYPE_BITFIELD,
    TAPE_TYPE_VECTOR,      // a vector_size typedef's: `inner` its element, `count` its elements
    TAPE_TYPE_BITINT,      // _BitInt(N): bit_width N, BUSTER_TAPE_TYPE_SIGNED, `inner` the standard integer type of its
                           // size and signedness (c_tape_bitint.c)
    TAPE_TYPE_HALF         // _Float16 (bit_width 0) or __bf16 (BUSTER_TAPE_HALF_BF16), TAPE_CLASS_HALF (#4252)
} TapeTypeKind;

#define BUSTER_TAPE_HALF_BF16 1u

#define BUSTER_TAPE_TYPE_COMPLETE  0x01u
#define BUSTER_TAPE_TYPE_VARIADIC  0x02u // a function's
#define BUSTER_TAPE_TYPE_OLD_STYLE 0x04u // a function declared with (); a vector's: ext_vector_type's (BUSTER_TAPE_TYPE_EXT_VECTOR)
#define BUSTER_TAPE_TYPE_EXT_VECTOR 0x04u
#define BUSTER_TAPE_TYPE_PACKED    0x08u
#define BUSTER_TAPE_TYPE_SIGNED    0x10u // a bit-field's
#define BUSTER_TAPE_TYPE_FLEXIBLE  0x20u // an array without a size
// A record of 16 bytes with a long double in it (tape_cc_record_x87 has the ABI's cases): one that is long doubles
// and nothing else, which is passed in memory and returned on the x87 stack; one whose classes the path doesn't
// decide, which it neither passes nor returns. A record of 16 bytes with a __float128 in it is one of the second
// (#4096): the ABI's SSEUP, which it would need, is no class of the path's.
#define BUSTER_TAPE_TYPE_X87       0x40u
#define BUSTER_TAPE_TYPE_UNCLASSED 0x80u

// What a type's copy is for: a packed record's member's view (tape_cc_packed_view), whose address only a cast to an
// integer or to a pointer to bytes or void takes without clang's -Waddress-of-packed-member (#4109).
#define BUSTER_TAPE_MARK_PACKED_VIEW 0x01u
// An array whose size isn't in the type (#4244): a declaration's whose size waits to be read (c_tape_constants.c), or a
// variable length array's, its size in bytes in the frame's slot its count names (c_tape_vla.c).
#define BUSTER_TAPE_MARK_VARIABLE 0x04u
// A function's record that a noreturn attribute on a typedef, an object, a parameter or a member made its own (#4720,
// tape_cc_noreturn_type): a pointer to a function without it may not be converted to a pointer to it.
#define BUSTER_TAPE_MARK_NORETURN 0x08u
// A union with GNU's transparent_union attribute: its arguments and parameters take its first member's convention
// (c_tape_transparent.c, #4243).
#define BUSTER_TAPE_MARK_TRANSPARENT 0x10u
// A typedef's aligned(N) below its type's alignment (tape_cc_aligned_view, #4329): the type's copy with the smaller
// alignment, compatible with the type; an array of such copies carries the mark too.
#define BUSTER_TAPE_MARK_ALIGNED_VIEW 0x02u

// A record with a field that is const itself (#3820), or a record field that has one: as clang's RecordType's
// hasConstFields, which makes an assignment of the record its error (an array of const elements counts, an array of
// such records doesn't); and as its default initialization's rule (-Wdefault-const-init-field-unsafe, through a
// struct's or a union's fields, but not an array's elements, nor a const array's).
#define BUSTER_TAPE_RECORD_CONST_ASSIGN 0x01u
#define BUSTER_TAPE_RECORD_CONST_INIT   0x02u

// The System V classes of a record of 16 bytes or fewer, two bits for each of its four 4-byte quarters.
#define BUSTER_TAPE_ABI_NONE 0u
#define BUSTER_TAPE_ABI_INTEGER 1u
#define BUSTER_TAPE_ABI_SSE 2u
#define BUSTER_TAPE_ABI_MEMORY 0xffu

// An open compound literal (an expression's frame, TAPE_OP_PAREN with token TAPE_LBRACE): its object, a slot of the
// frame, and its initializer's nesting (TapeCC.compound_frames, c_tape_cc.c's TapeInitFrame).
typedef struct TapeInitFrame TapeInitFrame;

// An initializer list's walk, as -Winitializer-overrides asks of it (c_tape_cc.c's tape_cc_init_jump), in bits of the
// object: where the entries written since the walk last jumped start, the lowest and the highest place of the runs it
// logged, the walk's first entry in TapeCC.init_spans, whether a jump went back below the highest place (#3820), and
// TapeCC.init_kept where the current run started and TapeCC.init_unions where the walk did (#4203).
typedef struct TapeInitTrack TapeInitTrack;
struct TapeInitTrack
{
    uint64_t run_start;
    uint64_t low;
    uint64_t high;
    uint64_t string_low;       // the hull, in bits, of the char arrays the walk initialized with strings (#4366)
    uint64_t string_high;
    uint32_t base;
    uint32_t checking;
    uint32_t kept;
    uint32_t unions;
};

typedef struct TapeCompound TapeCompound;
struct TapeCompound
{
    uint32_t type;
    int32_t base;              // its slot's offset from rbp
    uint32_t frame_base;       // its first frame
    uint32_t depth;            // its frames
    uint8_t declaration;       // a statement expression's declaration's object: its end leaves no value
    uint8_t filled;            // a vector's filled whole at its `{` (tape_cc_vector_fill): its list read, its `}` next
    uint32_t entry_effects;    // tape_cc_init_effects where the current element's expression started (TapeCC.init_kept)
    TapeInitTrack track;
};

// A statement expression's open statement: a block, an if's arms, a do's body.
typedef enum TapeStmtControlKind
{
    TAPE_SC_BLOCK,
    TAPE_SC_IF_THEN,           // chain: the jumps where the condition is false
    TAPE_SC_IF_ELSE,           // chain: the jump over the else arm
    TAPE_SC_DO_BODY,           // top: the body's start; chain: its breaks; undo_mark: its continues (c_tape_stmt_loops.c)
    TAPE_SC_WHILE_HEAD,        // top: the condition's start
    TAPE_SC_WHILE_BODY,        // top: the condition's start; chain: the false jumps and the breaks
    TAPE_SC_FOR_INIT,          // undo_mark: the for's scope
    TAPE_SC_FOR_COND,          // top: the condition's start; undo_mark: the for's scope
    TAPE_SC_FOR_BODY           // top: the step's start (the condition's without one); chain: the exits; undo_mark: the scope
} TapeStmtControlKind;

typedef struct TapeStmtControl TapeStmtControl;
struct TapeStmtControl
{
    uint16_t kind;
    uint16_t reach;            // the statements' reachability (#3820), as TapeControl.flags has it
    uint32_t chain;
    uint32_t top;
    uint32_t undo_mark;
};

#define BUSTER_TAPE_STMT_EXPR_CONTROLS 16u

// An open statement expression (TAPE_OP_PAREN with token TAPE_SEMI): its scope, the declaration being read, and its
// open statements (whose conditions are frames of the engine too: TAPE_OP_PAREN with token TAPE_KW_IF, TAPE_KW_DO or
// TAPE_KW_WHILE, and a for's step TAPE_KW_FOR's).
typedef struct TapeStmtExpr TapeStmtExpr;
struct TapeStmtExpr
{
    uint32_t undo_mark;
    uint32_t spec_type;        // the declaration's specifiers' type, for its declarators after a comma
    uint32_t spec_align;
#if BUSTER_TAPE_DWARF
    uint32_t spec_dtype;       // and as spelled (typeof's operand's type is its handle: an expression spells none)
#endif
    uint8_t declaring;         // a declaration's initializer, not an expression statement, is being read
    uint8_t typedef_names;     // ... of a typedef
    uint8_t control_count;
    TapeStmtControl controls[BUSTER_TAPE_STMT_EXPR_CONTROLS];
};

#define BUSTER_TAPE_COMPOUND_OPEN 16u
#define BUSTER_TAPE_COMPOUND_FRAMES 512u // BUSTER_TAPE_COMPOUND_OPEN literals of BUSTER_TAPE_INIT_FRAMES each
#define BUSTER_TAPE_STMT_EXPR_OPEN 16u

// A static nodebug function's body, waiting for a use (TapeCC.deferred).
// The floating-point pragmas' state (#4248, tape_cc_pragma_fp): the immediate of the binding no identifier has, which a
// block's pragma binds as a declaration binds a name, so that the block's end restores what its start had. Its bits are
// BUSTER_TAPE_FP_ENV's and BUSTER_TAPE_FP_STRICT's.
#define BUSTER_TAPE_FP_SLOT 0u

typedef struct TapeDeferred TapeDeferred;
struct TapeDeferred
{
    uint32_t sym;
    uint32_t type;
    uint32_t name;
    uint32_t first;            // its tokens (TapeCC.deferred_kinds), from its { to its }
    uint32_t count;
    uint32_t names_first;      // its parameters' names (TapeCC.deferred_names)
    uint32_t name_count;
    uint32_t compiled;
    uint32_t fp;               // the floating-point pragmas' state at its definition (BUSTER_TAPE_FP_SLOT's)
    uint32_t text_section;     // and #pragma clang section's text there (TapeCC.text_section, #4252)
};

typedef struct TapeType TapeType;
struct TapeType
{
    uint8_t kind;          // TapeTypeKind
    uint8_t flags;         // BUSTER_TAPE_TYPE_*
    uint8_t abi;           // a record's quarters' classes, or BUSTER_TAPE_ABI_MEMORY
    uint8_t bit_offset;    // a bit-field's first bit in its storage unit
    uint8_t bit_width;
    uint8_t qualified;     // a record's const fields: BUSTER_TAPE_RECORD_CONST_*
    uint8_t marks;         // BUSTER_TAPE_MARK_*
    uint8_t vector_state;  // cached tape_cc_record_holds_vector: 0 unknown, 1 no vector, 2 holds vector (#3743)
    uint32_t size;
    uint32_t align;
    uint32_t inner;        // an array's element, a function's result, a bit-field's declared type, an aligned record's original index
    uint32_t count;        // an array's elements, a function's parameters, a record's members
    uint32_t first;        // a function's first parameter type (TapeCC.params), a record's first member (TapeCC.members)
    uint32_t tag;          // a record's tag's identifier
};

_Static_assert(sizeof(TapeType) == 32u, "a type record is half a cache line");

typedef struct TapeMember TapeMember;
struct TapeMember
{
    uint32_t name;         // its identifier, 0 for an anonymous record's
    uint32_t type;
    uint32_t offset;
    uint32_t pad;
};

// A 64-byte cache-line 4-way bucket of record members keyed by (record | ((uint64_t)name << 32)):
// packs all 4 keys contiguously for pure 128-bit XMM vpcmpeqq+vpackssdw+vmovmskps lookup with single 64-bit
// packed vals[w] load (low 32: type, high 32: offset | underaligned) and zero YMM/ZMM vzerouppers (#4640).
typedef struct TapeMemberBucket TapeMemberBucket;
struct TapeMemberBucket
{
    uint64_t keys[4];      // record | ((uint64_t)name << 32); 0 for an empty slot
    uint64_t vals[4];      // (uint64_t)type | ((uint64_t)(offset | underaligned) << 32)
};
_Static_assert(sizeof(TapeMemberBucket) == 64u, "a member bucket is one cache line");

// ---------------------------------------------------------------------------------------------------------------------
// Values. An operand of an expression is 16 bytes, written and copied whole. It describes where the value is, and
// code is made for it as late as its use allows: an object named in the source stays a memory operand until an
// instruction can take it as one. An identifier's binding is a value too: naming a variable copies its binding.

typedef enum TapeValueKind
{
    TAPE_VALUE_NONE,           // no binding
    TAPE_VALUE_IMM,            // a constant: imm (a floating one's bits as a double's; a long double's index in TapeCC.f80_values)
    TAPE_VALUE_LOCAL,          // the object at [rbp + disp]
    TAPE_VALUE_GLOBAL,         // the object at sym + disp
    TAPE_VALUE_IND,            // the object at [reg + index * scale + disp]
    TAPE_VALUE_IND_SLOT,       // the object at [[rbp + sym] + disp]: an IND whose register was spilled
    TAPE_VALUE_REG,            // in a general register
    TAPE_VALUE_XMM,            // in an xmm register
    TAPE_VALUE_FLAGS,          // a condition: true where the code `reg` holds or control came by true_list
    TAPE_VALUE_ADDR_LOCAL,     // the address rbp + disp
    TAPE_VALUE_ADDR_GLOBAL,    // the address sym + disp
    TAPE_VALUE_REG_DISP,       // the address reg + disp
    TAPE_VALUE_VOID,           // nothing: a void call's result
    TAPE_VALUE_TYPEDEF,        // a binding only: the name is a type's
    TAPE_VALUE_GLOBAL_GOT,     // a binding only: an object another module may define, reached through the GOT
    TAPE_VALUE_BUILTIN,        // a builtin function: imm is its TapeBuiltin
    TAPE_VALUE_TLS,            // a binding only: a thread-local object, reached by its offset from the thread pointer
    TAPE_VALUE_ADDR_WIDE,      // a constant expression's address sym + an offset past 32 bits: disp names the offset in
                               // TapeCC.wide_offsets (#3820); nothing but a static initializer takes it
    TAPE_VALUE_DEPRECATED      // a binding only: a deprecated typedef's name (#4252), which no reader takes as a type's or
                               // as an object's, so that the unit leaves where the name is used
} TapeValueKind;

#define BUSTER_TAPE_KINDS_BIT(k) (1u << (k))

// An object in memory (a binding's, or a member's) that is a pointer const itself, `int *const p`, whose handle can't
// say so (BUSTER_TAPE_TYPE_CONST is its pointee's): its assignment, ++ or -- is clang's error (#3820). The flag's bit
// is a register value's top bit of its arms (BUSTER_TAPE_VALUE_ARMS), which a value has only once it is loaded, as no
// object is: a load sets the flags anew.
#define BUSTER_TAPE_VALUE_OWN_CONST 0x80u

// A value in memory that is no object (#3820): a record a call, a conditional or an assignment gave, a comma's value,
// a cast's and a unary +'s (tape_cc_not_object). Its assignment, ++, -- and address are clang's errors; a member keeps
// the mark, and an array's decay drops it (its elements are objects). The bit is BUSTER_TAPE_VALUE_WIDE_SIGNED's, which is read of a
// 128-bit integer in a register or a constant alone, and no arm's, so no conversion check reads it; a load clears it.
#define BUSTER_TAPE_VALUE_TEMPORARY 0x02u

// A 128-bit integer in a register or a constant is a 64-bit value extended: by its sign with this flag, else by zeros.
#define BUSTER_TAPE_VALUE_WIDE_SIGNED 0x02u

// A vector in memory, or a record that holds one, whose value clang may know (#4252, tape_cc_vector_known): a compound
// literal's object, a const vector constants initialized, a result made of those and of constants alone. Clang folds
// what reads a scalar out of one (an element at a constant index, a builtin's scalar result) and may warn of the
// scalar's use, which the path, making it at run time, can't: such a read leaves the unit. The bit is an arm's, which
// a register's value has; a load clears it.
#define BUSTER_TAPE_VALUE_KNOWN 0x40u

// A register or element value made from a const object's read by an operator, a cast's operand aside (#4584): clang
// folds such a value in an implicit conversion's check where its initializer is known, and the path leaves for a
// narrowing conversion of it (tape_cc_conversion_check). The bit is BUSTER_TAPE_VALUE_OWN_CONST's, which only an
// object's place carries (a register or indirect value is no place here, and a load sets flags anew); a conditional's
// result carries its arms' summary in the bits below it instead (BUSTER_TAPE_CONST_DERIVED there).
#define BUSTER_TAPE_VALUE_CONST_DERIVED 0x80u
// A vector element in memory (tape_cc_vector_index, c_tape_vector.c): its address is clang's error ("address of
// vector element requested"), which the path's & doesn't take but __builtin_addressof does (#4253). Bit 0 of a
// memory value's flags: the dirty and hint bits are bit 0 of a register's and a builtin's, and the arms summary
// and the const-derived test read bits 2 and up only (c_tape_values.c), so no reader of a loaded value sees it;
// a load clears it.
#define BUSTER_TAPE_VALUE_VECTOR_ELEMENT 0x01u

// An assignment's memory result was already written (#4196), so discarding it must not introduce a volatile load.
// Actual volatile destinations keep their converted result separately (#4280); a nonvolatile destination can still
// carry this mark when its pointed-to type is volatile. The bit is BUSTER_TAPE_VALUE_WIDE_POOL's, which a constant
// alone has, and an arm's, which a register's does; a load clears it.
#define BUSTER_TAPE_VALUE_WRITTEN 0x04u
// The mark for a place of the type `type` once written: a type volatile at any level's alone (a register's arms keep
// their bit), without a branch.
#define BUSTER_TAPE_WRITTEN_MARK(type) ((uint32_t)(((type) & BUSTER_TAPE_TYPE_VOLATILES) != 0) * BUSTER_TAPE_VALUE_WRITTEN)

// The kinds that hold a general register, and the ones that are an object in memory.
#define BUSTER_TAPE_KINDS_GP (BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_IND) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_REG) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_REG_DISP))
#define BUSTER_TAPE_KINDS_MEMORY (BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_LOCAL) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_GLOBAL) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_IND) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_IND_SLOT))
// A symbol or its address: discarded, a link's unit keeps it (tape_cc_discard, tape_cc_keep_symbol).
#define BUSTER_TAPE_KINDS_SYMBOL (BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_GLOBAL) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_ADDR_GLOBAL))

#define BUSTER_TAPE_INDEX_PRESENT 0x80u

// A LOCAL binding's sym, unused otherwise: a register object's, whose address isn't taken, and a parameter declared as
// an array, which is a pointer: sizeof of it is -Wsizeof-array-argument's (#3820). A const object clang folds to zero:
// a scalar its initializer gave the constant 0, an aggregate with an initializer (a divisor, tape_cc_const_zero). A
// parameter, which has no initializer clang could read, const or not (tape_cc_constant_p, #4252).
#define BUSTER_TAPE_LOCAL_REGISTER 1u
#define BUSTER_TAPE_LOCAL_ARRAY_PARAM 2u
#define BUSTER_TAPE_LOCAL_CONST_ZERO 4u
// A const object with an initializer (#4584): clang folds a read of it in an implicit conversion's check where the
// initializer's value is one it can fold (other const objects' reads too), which the path doesn't keep
// (tape_cc_conversion_check leaves where it narrows).
#define BUSTER_TAPE_LOCAL_CONST_KNOWN 8u
#define BUSTER_TAPE_LOCAL_PARAM 16u
// ... and one whose initializer stored a constant (`const int c = 5;`), which clang folds where a logical operator's
// operand is checked (-Wconstant-logical-operand, #4730) and in expressions generally (#4584, whose name it also
// carries below: one fact, one bit).
#define BUSTER_TAPE_LOCAL_CONST_FOLDED 32u
#define BUSTER_TAPE_LOCAL_CONST_VALUE BUSTER_TAPE_LOCAL_CONST_FOLDED
// A pointer const itself whose initializer may be an address constant (#4252, tape_cc_const_pointer_note): clang folds
// a read through it of a const object (#4584), as it can't through one a call or a local's value gave (the compiler's
// own `const TapeSlot* const slot = front_intern_slot(...)`).
#define BUSTER_TAPE_LOCAL_CONST_POINTER 64u

// A const local with an initializer, as clang's -Wconstant-conversion folds a read of it (#4252, TapeCC.const_locals):
// its place (`reg`, `disp`: a home or rbp, and its slot), what clang makes of its initializer, and a constant's value
// in the local's own class. A function's are noted at their declarations (tape_cc_const_local_note) and looked up,
// the newest first, where a narrowing reads one (tape_cc_const_local_find), so that a slot another scope reuses never
// gives the older local's note. Past BUSTER_TAPE_CONST_LOCALS a function's later ones are unknown.
typedef struct TapeConstLocal TapeConstLocal;
struct TapeConstLocal
{
    int64_t value;
    int32_t disp;
    uint32_t size;             // its bytes: a member's or an element's read, inside them, is the local's
    uint8_t reg;
    uint8_t state;             // BUSTER_TAPE_CONST_LOCAL_*
    uint16_t first;            // BUSTER_TAPE_CONST_LOCAL_MEMBERS': its first in TapeCC.const_members, and how many
    uint16_t count;
};

#define BUSTER_TAPE_CONST_LOCALS 64u
#define BUSTER_TAPE_CONST_LOCAL_UNKNOWN 0u   // clang may fold it, to a value the path doesn't know: a narrowing read leaves
#define BUSTER_TAPE_CONST_LOCAL_VALUE 1u     // its initializer was a constant, `value`
#define BUSTER_TAPE_CONST_LOCAL_RUNTIME 2u   // clang can't fold its initializer: a read is never a constant to clang
#define BUSTER_TAPE_CONST_LOCAL_MEMBERS 3u   // a structure's or an array's of constants alone: its members' values (first, count)

// A const aggregate local's initialized member (#4252, tape_cc_const_local_members): its place in the local, its bytes
// and its value in its own class, where the path read it (`known`; a read of one it didn't keeps leaving). A place no
// member of its note covers is zero, as the initializer leaves it.
typedef struct TapeConstMember TapeConstMember;
struct TapeConstMember
{
    int64_t value;
    uint32_t offset;
    uint32_t size;
    bool known;
};

#define BUSTER_TAPE_CONST_MEMBERS 128u

typedef struct TapeValue TapeValue;
struct TapeValue
{
    uint32_t type;
    uint8_t kind;              // TapeValueKind
    uint8_t reg;               // a register, or FLAGS' condition code
    uint8_t index;             // IND: 0, or BUSTER_TAPE_INDEX_PRESENT | log2(scale) << 4 | the index register
    uint8_t flags;
    union
    {
        int64_t imm;
        struct
        {
            int32_t disp;
            uint32_t sym;      // GLOBAL, ADDR_GLOBAL: the object symbol; IND_SLOT: the slot's frame offset
        };
        struct
        {
            uint32_t true_list;  // FLAGS: jumps taken where the condition was already known true,
            uint32_t false_list; // and false
        };
    };
};

_Static_assert(sizeof(TapeValue) == 16u, "an expression's operand is 16 bytes");

typedef enum TapeOpKind
{
    TAPE_OP_BASE,              // an expression's bottom
    TAPE_OP_PAREN,
    TAPE_OP_CALL,              // a: the callee's place on the value stack; flags and token: its arguments' marks (BUSTER_TAPE_CALL_MARKS)
    TAPE_OP_INDEX,
    TAPE_OP_BINARY,            // token: the operator
    TAPE_OP_UNARY,             // token: the operator
    TAPE_OP_CAST,              // a: the type
    TAPE_OP_ASSIGN,            // token: the operator
    TAPE_OP_ANDAND,            // a: the false jumps so far
    TAPE_OP_OROR,              // a: the true jumps so far
    TAPE_OP_TERNARY,           // flags: the arm; a: the jumps to the else arm; b: the jump over it; c: the result's register
    TAPE_OP_SIZEOF,            // sizeof or _Alignof of an expression: token says which
    TAPE_OP_DEAD,              // code made above it is not kept: a: what ends it (TapeDeadEnd)
    TAPE_OP_PART               // __real__ or __imag__, a unary operator reduced off the hot unary switch: a: 1 for
                               // __imag__ (#4252, tape_cc_reduce_slow)
} TapeOpKind;

#define BUSTER_TAPE_LOCAL_STATICS 256u
// Enums declared before their definitions (tape_cc_enum_forward), and the file-scope typedefs of them.
#define BUSTER_TAPE_FORWARD_ENUMS 16u
#define BUSTER_TAPE_FORWARD_TYPEDEFS 32u
#define BUSTER_TAPE_DOTTED_LABELS 8u

// The most string literals a conditional format's arms hold (TapeCC.format_set).
#define BUSTER_TAPE_FORMAT_ARMS 8u

// A symbol a section, constructor or destructor attribute placed (#4252): the section's string (Tape.strings, from 1),
// and each priority from 1 (65536: none given); 0 where a declaration gave none.
#define BUSTER_TAPE_PLACED_MAX 1024u
// The over-aligned locals in scope at once that a label can follow (tape_cc_aligned_labels).
#define BUSTER_TAPE_ALIGNED_LOCALS 16u
struct TapePlaced
{
    uint32_t sym;
    uint32_t section;
    uint32_t constructor;
    uint32_t destructor;
    uint32_t no_builtin;       // 1: the function's definition has clang's no_builtin attribute
    uint32_t align;            // 0, or a function's aligned attribute past 16: where its code starts
    uint32_t preserve_most;    // 1: a function of clang's preserve_most convention (#4252, tape_cc_preserve_begin)
    uint32_t naked;            // 1: a naked function (#4252, tape_cc_naked_begin)
};
typedef struct TapePlaced TapePlaced;

// A declaration's rarer attributes, which TapeAttributes holds by an index from 1 (TapeAttributes.rare,
// tape_cc_rare_make) so that it stays 48 bytes and TapeSpec 64 (#4252): the unit's table only grows, and a copy of
// the attributes shares its record.
#define BUSTER_TAPE_RARE_MAX 4096u
struct TapeRareAttributes
{
    uint32_t string_params;    // the parameters format_arg names, a bit each from 0: pointers to a character (#4351)
    uint32_t integer_params;   // the parameters alloc_size and alloc_align name, a bit each from 0: integers (#4351;
                               // here since #4252 kept TapeSpec 64 bytes beside its typedef's name)
    uint32_t section;          // 0, or a section attribute's string's index (Tape.strings) from 1 (#4252)
    uint32_t constructor;      // 0, or a constructor attribute's priority from 1 (65536: none given), and
    uint32_t destructor;       // a destructor's (#4252)
    uint32_t no_builtin;       // 1 where clang's no_builtin attribute is (#4252)
    uint32_t unused;           // 1 where the unused attribute is: the -Wall variants' alone keep it (#4673)
    uint32_t preserve_most;    // 1 where clang's preserve_most attribute is (#4252)
    uint32_t naked;            // 1 where the naked attribute is (#4252)
    uint32_t diagnose;         // 1 where the error or warning attribute is (#4744): its calls leave
    uint32_t sentinel;         // 1 where a sentinel attribute is (#4744: its variadic subject is asked later)
    uint32_t tls_model;        // 0, or a tls_model attribute's model (#4907): 1 global-dynamic, 2 local-dynamic,
                               // 3 initial-exec, 4 local-exec (as c_check_program_lower.c's BUSTER_CHECK_LOWER_TLS_*)
};
typedef struct TapeRareAttributes TapeRareAttributes;

typedef struct TapeOp TapeOp;
struct TapeOp
{
    uint8_t kind;              // TapeOpKind
    uint8_t prec;
    uint8_t token;
    uint8_t flags;
    uint32_t a;
    uint32_t b;
    uint32_t c;
};

_Static_assert(sizeof(TapeOp) == 16u, "an expression's operator record is 16 bytes");

// Registers.
enum
{
    TAPE_RAX = 0,
    TAPE_RCX = 1,
    TAPE_RDX = 2,
    TAPE_RBX = 3,
    TAPE_RSP = 4,
    TAPE_RBP = 5,
    TAPE_RSI = 6,
    TAPE_RDI = 7,
    TAPE_R8 = 8,
    TAPE_R9 = 9,
    TAPE_R10 = 10,
    TAPE_R11 = 11
};

// The temporaries' registers: the caller-saved ones but r11, which is the emitters' own scratch.
#define BUSTER_TAPE_GP_TEMPS ((1u << TAPE_RAX) | (1u << TAPE_RCX) | (1u << TAPE_RDX) | (1u << TAPE_RSI) | (1u << TAPE_RDI) | (1u << TAPE_R8) | (1u << TAPE_R9) | (1u << TAPE_R10))
#define BUSTER_TAPE_XMM_TEMPS 0xffffu

// Condition codes, as the instruction encodings number them; a code's opposite is itself with bit 0 flipped.
enum
{
    TAPE_CC_B = 2,
    TAPE_CC_AE = 3,
    TAPE_CC_E = 4,
    TAPE_CC_NE = 5,
    TAPE_CC_BE = 6,
    TAPE_CC_A = 7,
    TAPE_CC_P = 10,
    TAPE_CC_NP = 11,
    TAPE_CC_L = 12,
    TAPE_CC_GE = 13,
    TAPE_CC_LE = 14,
    TAPE_CC_G = 15
};

// ---------------------------------------------------------------------------------------------------------------------
// The generator's state.

#define BUSTER_TAPE_VALUE_STACK 512u
#define BUSTER_TAPE_FOLD_PLACES 64u
#define BUSTER_TAPE_OP_STACK 512u
// The discarded addresses of symbols a link's unit keeps for its end (TapeCC.discarded): one vector of them. A unit
// with more that its object neither defines nor refers to, all at once, leaves.
#define BUSTER_TAPE_DISCARDED_MAX 16u
#define BUSTER_TAPE_USED_SYMBOLS 16u
#define BUSTER_TAPE_CONTROL_STACK 256u

typedef struct TapeUndo TapeUndo;
struct TapeUndo
{
    uint32_t ident;            // bit 31: a tag's binding
    uint32_t tag;              // the tag's binding before
    uint32_t tag_mark;         // the tag's tag_marks entry before
    TapeValue value;           // the name's binding before
};

typedef struct TapeControl TapeControl;
struct TapeControl
{
    uint8_t kind;              // TapeControlKind
    uint8_t flags;
    uint8_t switch_class;      // the selector before its integer promotion
    uint32_t break_list;       // jumps to its end
    uint32_t continue_list;    // jumps to its continue point, for a loop whose point comes later
    uint32_t top;              // a loop's head, where its back edge goes
    uint32_t a;                // per kind
    uint32_t b;
    uint32_t c;
    uint32_t undo_mark;        // the scope's first undo record
    uint32_t locals_mark;      // the frame's depth at the scope's start
    uint32_t enumerated;       // a switch's: its value's enum's type (0: none), for -Wswitch (#3820)
    int64_t constant;          // a switch's (BUSTER_TAPE_CONTROL_SWITCH_CONSTANT): its constant condition's value, promoted (#4744)
    uint32_t serial;           // its push's number in the unit: an enclosing control an asm goto's label shares (#4247)
#if BUSTER_TAPE_DWARF
    uint64_t place;            // -g's: a switch's keyword's place, the row of the dispatch made at its end
#endif
};

typedef struct TapeAsmCleanupEdge TapeAsmCleanupEdge;

typedef struct TapeLabel TapeLabel;
struct TapeLabel
{
    uint32_t ident;
    uint32_t offset;           // its place in .text, or 0 while it isn't defined
    uint32_t fixups;           // the jumps to it made before its definition
    uint32_t pad;              // the -Wall variant's: a goto or its address named it (c_tape_wall.c)
    uint32_t depth;            // controls open at its definition (#4247)
    uint32_t serial;           // its innermost control's serial there
    uint32_t jumps;            // direct gotos to it made before its definition
    TapeAsmCleanupEdge* cleanup_edges; // asm gotos under a cleanup that target it (c_tape_cleanup.c)
};

// A label's address written into a static object (`&&name` in its initializer): the relocation that gets the label's
// place at the function's end.
typedef struct TapeLabelRef TapeLabelRef;
struct TapeLabelRef
{
    uint32_t section;
    uint32_t reloc;            // its index among the section's relocations
    uint32_t label;
    int32_t addend;            // its reloc's addend before the label's offset is added (#4247)
};

// A local declared with a register's name (asm("r10")), for an asm statement's "r" operand that names it.
typedef struct TapeAsmLocal TapeAsmLocal;
struct TapeAsmLocal
{
    uint32_t ident;
    int32_t disp;
    uint32_t reg;
};

#define BUSTER_TAPE_ASM_LOCALS 8u

typedef struct TapeCase TapeCase;
struct TapeCase
{
    int64_t value;             // the case value's low half (a 128-bit switch's: value_high its high one)
    int64_t value_high;
    uint32_t offset;
    uint32_t pad;
};

// A long double constant: x87's 80 bits, as 16 bytes of an object hold them (c_tape_f80.c).
typedef struct TapeF80 TapeF80;
struct TapeF80
{
    uint64_t significand;
    uint16_t exponent;         // with the sign
    uint16_t zero[3];
};

_Static_assert(sizeof(TapeF80) == 16u, "a long double constant is a long double object's bytes");

#define BUSTER_TAPE_CALL_TABLE 1024u

// Homes (#3820): at most five a function (rbx, r12 to r15), and the returns whose restores the function's end can
// shorten where fewer were taken (past them, the census's registers are all saved and restored).
#define BUSTER_TAPE_HOMES_MAX 5u
#define BUSTER_TAPE_HOME_RETURNS 64u

// TapeCC.sym_targets' bits (#3820): the features of the function's target attribute (BUSTER_C_TAPE_FEATURE_*'s, the
// driver's reading of its string, READ's among them), whether it has one, and whether it is always_inline or flatten.
// Clang's check of target features looks at a direct call of an always_inline function, or any one in a flatten
// function, where either has a target attribute.
#define BUSTER_TAPE_TARGET_FEATURES 0xffffu
#define BUSTER_TAPE_TARGET_ATTRIBUTE 0x10000u
#define BUSTER_TAPE_TARGET_ALWAYS_INLINE 0x20000u
#define BUSTER_TAPE_TARGET_FLATTEN 0x40000u
// The target strings' answers kept, by their bytes' hash: clang's intrinsic headers give each of thousands of functions
// one of a few dozen strings.
#define BUSTER_TAPE_TARGET_CACHE 64u

// Constant expressions' addresses whose offsets pass 32 bits (TAPE_VALUE_ADDR_WIDE), and the static initializers'
// relocations of them, at most this many each (wide_offsets is a ring: a value names its creation's count).
#define BUSTER_TAPE_WIDE_OFFSETS 64u

// Two recent literals per set. Evicting a hint leaves its object's bytes intact.
#define BUSTER_TAPE_LITERAL_SET_BITS 9u
_Static_assert(BUSTER_TAPE_DATA_MAX < (UINT64_C(1) << 29), "a string section size fits the literal tag");

typedef struct TapeLiteralSlot TapeLiteralSlot;
struct TapeLiteralSlot
{
    uint32_t offset;
    uint32_t size_tag;  // size including NUL in 29 bits, three hash bits above it; zero is unused
};

// Pre-decoded scalar/bit-field member layout for tape_cc_init_struct_rows (#3743).
typedef struct TapeRowField TapeRowField;
struct TapeRowField
{
    uint64_t mask;             // bit mask before shift (both bit-fields and plain integer byte-widths!)
    int64_t lo;
    int64_t hi;
    uint32_t target_type;
    uint16_t offset;
    uint8_t shift;             // bit offset within storage unit (0 for plain integers)
    uint8_t flags;             // bit 1: _Bool, bit 2: enum target
};

// What the pass that makes a window's pairs (tape_cc_scan) leaves for the homes' censuses of the window's functions
// (#3743), 64 tokens a block: the names a census counts and those it marks, each list in the tokens' order, and where
// the braces come back to the unit's level (a function's body ends at the first after its brace). A block's masks
// and the lists' lengths before it give the place in a list of any token of the window.
typedef struct TapeScanBlock TapeScanBlock;
struct TapeScanBlock
{
    uint64_t names;            // its tokens in the names
    uint64_t marks;            // in the marks
    uint64_t closers;          // its } at the unit's level
    uint32_t names_before;     // the lists' lengths before the block
    uint32_t marks_before;
    uint32_t closers_before;
    uint32_t depth;            // the braces open before the block
};

typedef struct TapeScan TapeScan;
struct TapeScan
{
    TapeScanBlock* blocks;     // one more than the window's: the last holds the lists' lengths
    uint32_t* names;           // a name's id, BUSTER_TAPE_SCAN_PAIRED where a name is before it
    uint32_t* marks;           // a name's id, or BUSTER_TAPE_CENSUS_STOP's for an asm
    uint32_t* closers;         // the tokens; a census's two lists follow them
    uint32_t count;            // the window's tokens
    uint32_t capacity;         // the most a window has
    uint32_t closer_count;
    uint32_t depth;            // the braces open before the window
    uint32_t whole;            // nothing follows the tokens: a set-aside body's
};
// A #pragma weak ALIAS = TARGET (#4248): the two identifiers, and whether ALIAS's clone of TARGET's declaration is made
// (1), a function's (2), beside a declaration of its own (4), or the declaration that binds ALIAS's name (8)
// (tape_cc_weak_clone).
typedef struct TapeWeakAlias TapeWeakAlias;
struct TapeWeakAlias
{
    uint32_t name;
    uint32_t target;
    uint32_t cloned;           // 1 once cloned, 2 a function's, 4 beside a declaration of its own, 8 binding the name;
                               // the clone's order above
};

// A typeof's operand, or an __auto_type's initializer, typed before the specifiers that hold it are read
// (c_tape_typeof.c, #4249): the typeof's or the __auto_type's token (a window position, which tape_cc_refill moves
// with the window), the token after it as the specifier reader goes on, and the type.
#define BUSTER_TAPE_TYPEOFS 16u
// The flags of a frame that reads one ahead in an expression: the typeof's token after the construct's first token
// (0 to 15), and what the operand is.
#define BUSTER_TAPE_TYPEOF_OFFSET 0x0fu
#define BUSTER_TAPE_TYPEOF_AUTO 0x10u        // an __auto_type's initializer, which ends at `;`
#define BUSTER_TAPE_TYPEOF_STATEMENT 0x20u   // ... in a statement expression, whose statements read on after it
// The names of one __auto_type declaration's declarators, or of nested ones, marked at once (tape_cc_auto_type_mark);
// a name's mark is an unbound name's binding (TAPE_VALUE_NONE) whose imm is BUSTER_TAPE_AUTO_TYPE_MARK plus its place.
#define BUSTER_TAPE_AUTO_TYPE_MARKS 8u
// The typeofs one declaration's specifiers may read ahead, one at a time (tape_cc_typeof_retry): a chain of typeofs of
// type names is read from its innermost out.
#define BUSTER_TAPE_TYPEOF_TRIES 1024u
// The typeofs of type names a typeof's type name may hold one inside another, read from the innermost out
// (tape_cc_typeof_type_name).
#define BUSTER_TAPE_TYPEOF_CHAIN 256u
#define BUSTER_TAPE_AUTO_TYPE_MARK INT64_C(0x6175746f00000000)
// An __auto_type declarator's suffix kinds (tape_cc_auto_type_declarator, in c_tape_typeof.c, whose levels carry
// them): a function's parameters or an array's size after a parenthesized declarator's closing parenthesis
// (`*(*name)(void)` a function, `(*name)[3]` an array).
#define BUSTER_TAPE_AUTO_TYPE_FUNCTION 0x100u
#define BUSTER_TAPE_AUTO_TYPE_ARRAY 0x200u

typedef struct TapeTypeof TapeTypeof;
struct TapeTypeof
{
    uint32_t at;
    uint32_t end;
    uint32_t type;
    uint32_t own_const;        // a pointer const itself (BUSTER_TAPE_VALUE_OWN_CONST's sense)
    const uint8_t* kinds;      // the tokens' array `at` is a place of (the window's, or a replayed run's)
};

// The returns a protected function's checks are patched at (#4251): a function with more leaves under -fstack-protector.
#define BUSTER_TAPE_GUARD_SITES 4096u

#define BUSTER_TAPE_ALIGNAS_SYMS 32u
// What looks at each declaration with linkage (TapeCC.symbol_hooks): #pragma weak or GCC visibility, a weakref or a
// library builtin's function, and a declaration's `inline` without a storage class before it (#4252).
#define BUSTER_TAPE_HOOK_PRAGMAS 1u
#define BUSTER_TAPE_HOOK_INLINE  2u

typedef struct TapeCC TapeCC;
struct TapeCC
{
    // The window (tape_cc_refill reloads these).
    const uint8_t* kinds;
    const uint32_t* data;
    const uint8_t* pairs;      // beside kinds: each token's case as an operand with the token after it (tape_cc_scan)
    TapeScan* scan;            // and what the homes' censuses read of it
    TapeScan window_scan;      // the tape's window's
    TapeScan deferred_scan;    // a set-aside body's
    uint32_t pos;
    uint32_t extension_at;     // 0, or the token after an __extension__ last read: its operand isn't a literal
                               // for -Wstring-plus-char, as clang's extension expression isn't (#4729)
    uint32_t hold;             // UINT32_MAX, or the oldest token a reader still needs across refills
    uint32_t seq_start;        // UINT32_MAX, or the first token of the full expression being compiled, kept across
                               // refills for -Wunsequenced's second look (c_tape_sequence.c)
    uint32_t seq_mods;         // the assignments, ++ and -- compiled so far (BUSTER_TAPE_SEQ_END)
    uint32_t calls;            // the calls compiled so far: with seq_mods, an expression's effects (tape_cc_init_effects)
    uint8_t* seq_scratch;      // c_tape_sequence.c's tables: its masks, a full expression's tree, its regions
    uint64_t seq_scratch_capacity;
    uint64_t seq_scratch_used;
    uint8_t* window_pairs;     // the tape's window's pairs, made at each refill
    uint8_t* replay_pairs;     // the set-aside tokens' pairs

    // Code.
    uint8_t* cp;               // the next byte of code
    uint8_t* text;             // .text's first byte
    uint8_t* text_limit;       // past it a function gives up
    uintptr_t statement_limit; // a statement that starts with cp past it goes to tape_cc_statement_rare first: text_limit,
                               // or 0 while a cleanup is in scope (c_tape_cleanup.c)
    uint32_t dead;             // nesting of code that isn't kept; cp is in the scratch span while it isn't 0
    uint8_t* live_cp;          // cp where the kept code stopped,
    uint32_t live_gp;          // and the registers free there
    uint32_t live_xmm;
    uint32_t constant;         // nesting of constant expressions: a GOT object's name stays its symbol
    // A declaration's array size the folder doesn't read (c_tape_constants.c, #4244): the reason it gave, which
    // tape_cc_const_int may take back; the suffix being read is the declaration's own outermost (1); a size waits for
    // tape_cc_declaration, its first token's place past the hold, and the hold before it and the one it took.
    const char* const_unread;
    uint8_t array_declaration; // a declaration's own declarator is being read (1: decl, 2: sizeof type-name)
    uint8_t array_suffix;
    uint8_t const_pending;
    uint8_t const_depth;       // tape_cc_const_fold's nesting (a _Generic's arm, a type name's array size in sizeof's)
    // The size tape_cc_const_resolve reads by the engine, which must be an integer constant expression: 1 where the
    // array can't be variable, 2 where it can (tape_cc_const_skipped).
    uint8_t const_ice;
    // A pointer cast that size evaluated (#4714): no integer constant expression, though its value may fold to one.
    uint8_t const_pointer_cast;
    uint8_t sizeof_vla_active;
    // Reads of still-unset locals in unevaluated operands (tape_wall_used): an indirect variable array's sizeof
    // evaluates its operand after all where the full pipeline warns, so its close reads the count's change.
    uint32_t unevaluated_unset_reads;
    uint32_t const_pending_start;
    uint32_t const_pending_outer;
    uint32_t const_pending_held;
    uint32_t sizeof_vla_held;
    // What code that isn't kept did that its bytes don't show (#4122): a volatile object's read it skipped, a comma's
    // left operand that isn't a constant. __builtin_constant_p's argument starts it at 0 (tape_cc_constant_p).
    uint32_t unseen;
    // 1 while the innermost constant expression is __builtin_constant_p's argument: its commas are the answer's
    // (TapeCC.unseen), not a constant initializer's (tape_expr_comma).
    uint32_t constant_p;
    // Nonzero while __builtin_constant_p's argument is compiled into kept code in the program's floating-point
    // environment (#4248, tape_cc_constant_p_live): a floating operation of constants folds where its result is exact.
    uint32_t fp_query;
    // 1 once such an argument folded a floating operation, conversion or truth (tape_fp_exact): clang's code for it is
    // a constrained operation, whose value isn't a constant (tape_cc_constant_p).
    uint32_t fp_folded;
    // What the full pipeline's checks ask of an operation's place (#3820): code no path reaches is quiet where a
    // statement after a return or a jump, or a branch a constant condition never takes, is (clang's
    // DiagRuntimeBehavior); a condition's constant, for the statements' reachability (BUSTER_TAPE_CONDITION_*).
    uint32_t unreachable;
    uint32_t condition;
    // What the last operation that made a value was (BUSTER_TAPE_LAST_*): an expression statement or a comma's left
    // operand discards a value that has no effect only where the full pipeline says so (-Wunused-value), and a call of
    // a noreturn function as a whole statement ends what follows it.
    uint32_t last;
    uint32_t last_sizeof_type; // the queried type when last holds BUSTER_TAPE_LAST_SIZEOF

    // An expression's stacks.
    TapeValue* vtop;           // the top operand
    TapeOp* otop;              // the top operator
    const TapeOp* brace_base;  // the bottom of the expression that is a brace's element (tape_cc_brace_element), or NULL
    uint32_t gp_free;          // the temporaries' registers that hold nothing
    uint32_t xmm_free;

    // Bindings.
    TapeValue* bindings;       // by identifier
    uint32_t* tags;            // by identifier: a record's or enum's type, 0 for none
    uint32_t* tag_marks;       // by identifier: the undo index of the tag's binding plus 1, 0 at file scope or none
    uint32_t* globals;         // by identifier: its object symbol at file scope, 0 for none
    uint8_t* type_classes;     // by type base index
    TapeType* types;
    uint32_t type_count;
    uint32_t enum_type_count;  // the enums' entries used (BUSTER_TAPE_ENUM_FIRST up)
    uint32_t enum_constant;    // the type of the enumerators the enum being defined binds (0: none)
    int64_t* enum_values;      // every enum's enumerators' values, each enum's together (its enumerators' entry's `first`)
    uint32_t enum_value_count;
    uint32_t type_capacity;
    uint32_t ident_capacity;   // the bindings' tables cover identifiers below it
    uint32_t* vector_ids;      // a piped compile's: the vector builtins' names' ids, which the pipe interns when the
                               // front's thread starts, 0 until then (tape_cc_vector_builtins_bind interns a name
                               // itself where it is 0); NULL otherwise
    uint32_t* special_ids;     // ... and setjmp's family's, after them (tape_cc_census_specials's, alike)

    // The function being compiled.
    int32_t locals;            // bytes of the frame the locals in scope take
    int32_t temps;             // ... with the current expression's temporaries
    int32_t frame_max;
    uint32_t out_args_max;     // bytes of stack arguments its calls need
    uint32_t frame_patch;      // where its `sub rsp` immediate is
    uint32_t function_type;
    uint32_t function_start;
    int32_t return_slot;       // where a memory-class result's address is kept
    int32_t va_save;           // a variadic function's register save area
    uint32_t va_gp;            // the named parameters' general registers and vector registers
    uint32_t va_fp;
    uint32_t va_stack;         // the first unnamed stack argument's offset from rbp
    uint32_t scope_depth;      // 0 at file scope
    // Homes (#3820): the locals and parameters whose objects are callee-saved registers. The function's census
    // (tape_cc_census) names up to five before its code (home_ids, by how often the body names them); a declaration of
    // one whose type a register holds takes the next register (home_regs, in that order) the first time. The prologue
    // saves home_count registers and every return restores them; the function's end drops those none took.
    uint32_t home_count;
    uint32_t home_used;
    uint32_t home_ids[8];
    uint8_t home_regs[8];      // by census slot: its register, 0 until a declaration takes one
    uint32_t home_held;        // by register: the homes a declaration in scope holds (tape_cc_scope_close gives them back)
    uint32_t home_push_at;     // the prologue's pushes
    uint32_t function_returns;  // the function's first epilogue in TapeCompiled.returns (#4734)
    uint32_t home_return_count; // the returns' restores (each where the code is), BUSTER_TAPE_HOME_RETURNS of them kept
    uint32_t home_returns[BUSTER_TAPE_HOME_RETURNS];
    uint32_t census_ready;     // a census ran: setjmp's family is marked
    uint32_t* census;          // by identifier: the census's word (BUSTER_TAPE_CENSUS_*)
    uint32_t* census_params;   // the parameters it marked
#ifdef BUSTER_TAPE_HOME_CHECK
    uint32_t home_misuse;      // a home's register encoded as a memory operand's base (a check build's)
#endif

    TapeUndo* undo;
    uint32_t undo_count;
    uint32_t aligned_init_undo; // the innermost in-scope over-aligned local's binding undo, counted from 1 (0: none)
    uint32_t undo_capacity;

    TapeControl* controls;     // BUSTER_TAPE_CONTROL_STACK of them
    uint32_t control_count;
    uint32_t control_serial;   // controls pushed so far in the unit (TapeControl.serial)
    // A conditional in the return expression being read had a local's address as an arm (-Wreturn-stack-address, #4331):
    // the join keeps no kind for the arm, so the return of a pointer refuses (tape_cc_return_value resets it).
    bool stack_arm;
    // The registers that hold a decayed address of an array in this frame reached through its slot (a variable length or
    // an over-aligned one's, whose kind the load drops: #4668), a bit each: a comparison's or a difference's operand
    // drops its bit, and a return of a pointer refuses while one is set (tape_cc_return_value resets them).
    uint32_t slot_regs;
    bool stack_cast; // a stack address cast to a 64-bit integer since the return began (#4730)

    TapeLabel* labels;
    uint32_t* label_idents;    // dense parallel identifier array for 16-wide AVX-512 lookup (#4637)
    uint32_t label_count;
    TapeLabelRef* label_refs;
    uint32_t label_ref_count;
    uint32_t label_ref_capacity;
    uint32_t asm_local_count;
    uint32_t asm_unique;       // the asm statements compiled so far: %='s number (c_tape_asm.c)
    // The labels templates defined that the object names (#4252, c_tape_asm.c's tape_asm_labels): their symbols.
    uint32_t asm_labels[16];
    uint32_t asm_label_count;
    struct TapeAsmCache* asm_cache; // the templates assembled so far (c_tape_asm.c), from the first asm statement on
    bool computed_gotos;       // the function has a `goto *`,
    bool label_addresses;      // and a `&&name`

    TapeCase* cases;           // the open switches' cases, innermost last
    uint32_t case_count;
    uint32_t case_capacity;
    uint64_t* case_keys;       // four scratch columns (two halves, from and to) for sorting a completed switch's values
    uint64_t* enum_keys;       // two scratch columns for an enum switch's -Wswitch check (tape_cc_switch_enum_check)

    TapeF80* f80_values;       // the long double constants: a constant value's imm is its index here (c_tape_f80.c)
    uint32_t f80_count;
    uint32_t f80_capacity;

    TapeMember* members;
    uint32_t member_count;
    uint32_t member_capacity;
    TapeMemberBucket* member_buckets;       // a power of two of 4-way cache-line buckets, half full at most
    TapeMemberBucket* member_buckets_other; // its other span, so that what a unit touches stays as small as its members
    TapeMemberBucket* member_buckets_spare; // full span backing a compact initial member_buckets if it ever grows (#3743)
    uint32_t* member_indexes;               // per way of member_buckets: the member's index in its record (#4387), a designator's
    uint32_t* member_indexes_other;         // the same spans as member_buckets_other and member_buckets_spare
    uint32_t* member_indexes_spare;
    uint32_t member_buckets_other_used;
    uint32_t member_bucket_mask;
    uint32_t member_slot_count;

    uint32_t* params;          // function types' parameter types
    uint32_t param_count;
    uint32_t param_capacity;
    uint32_t* param_names;     // the last parsed function declarator's parameter names
    uint32_t param_name_count;

    // A function definition's tokens before its body, for __PRETTY_FUNCTION__ (c_tape_pretty.c): tape_cc_compile holds
    // a file-scope declaration's tokens from its first (header_held) and tape_cc_header_take copies them.
    uint8_t* header_kinds;
    uint32_t* header_data;
    uint32_t header_count;
    const char* header_missing; // why the function being compiled has no tokens kept, NULL where it has
    uint8_t header_held;
    uint8_t pretty_ready;       // the function being compiled has its __PRETTY_FUNCTION__ spelled (TapeCC.pretty)

    uint8_t* replay_kinds;     // tokens set aside to compile later (a for statement's third expression)
    uint32_t* replay_data;
    uint32_t replay_used;
    uint32_t replay_capacity;

    Tape* tape;
    TapeCompiled* compiled;
    const CTapeRequest* request;
    const char* bail;
    bool pic;
    bool library;              // CTapeRequest.library: -fPIC's thread-locals by general-dynamic (#4702)
    bool cf_branch;            // -fcf-protection=branch (#4251): endbr64 at every function's entry (CTapeRequest.cf_protection)
    bool stack_clash;          // CTapeRequest.stack_clash: a frame of a page or more is probed (tape_cc_probe_frame, #4251)
    bool gnu_inline;           // CTapeRequest.gnu_inline: an extern inline definition is the one not emitted (#4251)
    // The stack protector (#4251, CTapeRequest.stack_protector): its kind, whether the function compiled asks for one,
    // where its prologue's store is and its returns' checks are (their count, past which the function leaves), the
    // canary's slot, and __stack_chk_fail's name and symbol.
    uint8_t stack_protector;
    // The function's frame's rarer parts, read at its start, at each return and at its end (one test each): bit 0 the
    // stack protector's, bit 1 preserve_most's (#4252): the registers its convention keeps past System V's, saved to
    // slots from preserve_slot by the prologue (BUSTER_TAPE_PRESERVE_* of preserve_mask) and loaded before each return,
    // the stores ending preserve_end bytes into the function.
    uint8_t frame_rare;
    uint16_t preserve_mask;
    int32_t preserve_slot;
    uint32_t preserve_end;
    bool guard;
    bool guard_addressed;      // a local's address was taken in the function (tape_cc_address): -strong's guard,
                               // and __builtin_dump_struct's arguments' (c_tape_dump.c)
    uint32_t guard_store;
    uint32_t guard_site_count;
    uint32_t* guard_sites;     // BUSTER_TAPE_GUARD_SITES of them, from the arena with a stack protector alone
    int32_t guard_slot;
    uint32_t id_stack_chk_fail;
    uint32_t guard_sym;
    bool unsigned_char;
    bool pending_function;     // a function's definition read up to its body (tape_cc_declaration)
    uint32_t pending_sym;
    uint32_t pending_type;
    uint32_t pending_name;
    uint32_t static_counter;   // for the names of functions' static objects
    uint32_t inline_mark;      // the symbols' count where a declaration's `inline` was read (tape_cc_inline_definition)
    uint32_t inline_definitions; // C99 inline definitions read: their names' symbols are marked until the unit's end
    // The always_inline ones among them (#4700): pairs of the name's symbol and its body's, whose calls reach the body,
    // as clang inlines each call at -O0 and leaves no reference to the name. Past the room the unit leaves.
    uint32_t always_inline_pairs[2u * 128u];
    uint32_t always_inline_count;
    uint32_t function_sym; // the symbol of the function being compiled, 0 outside one (#4850: a body's self-call)
    uint32_t incomplete_tentatives; // tentative definitions of arrays without their sizes (BUSTER_TAPE_SYM_INCOMPLETE)
    // Enums declared before their definitions: each one's placeholder type until its definition, and the file-scope
    // typedefs of one, given the enum's type then (tape_cc_enum_forward, tape_cc_enum_complete).
    uint32_t forward_enum_count;
    uint32_t forward_typedef_count;
    // Functions' static objects (each its function's name and its own, the first BUSTER_TAPE_LOCAL_STATICS of
    // local_static_count) and the asm labels with a '.' (TapeCompiled.names), which clang's name for such an object
    // could be: the full pipeline refuses a label that is (#3820).
    uint32_t local_static_count;
    uint32_t dotted_label_count;
    uint32_t param_lists;      // the parameter lists the declarators have open: a tag new there is -Wvisibility's (#3820)
    uint32_t detached;         // the unselected _Generic associations being read: run-time diagnostics speak there (#3820)
    // The symbols a block declared (an extern object, a function): their later declarations, and theirs, are compared
    // with the symbol's type (#3820). Past the room the unit leaves.
    uint32_t star_arrays;      // the [*] parameters read so far: a function's definition can't have one (#3820)
    uint32_t register_params;  // the definition's own parameters declared register, a bit each (#3820)
    uint32_t array_params;     // ... and declared as arrays
    uint32_t const_params;     // ... and that are pointers const themselves (BUSTER_TAPE_VALUE_OWN_CONST)
    bool function_noreturn;    // the function being compiled is noreturn: a return, or its end reached, leaves (#3820)
    uint8_t musttail;          // inside a musttail return (tape_cc_musttail, #4245): 1, and 2 once its call is a jump
    bool function_popcnt;      // the command-line target permits POPCNT and this function has no target override
    // Target features (#3820): beside each function symbol its always_inline, flatten and target attributes, the last
    // one's features (BUSTER_TAPE_TARGET_*) and its string's index from 1 (the high half); the unit's features and the
    // function's being compiled (BUSTER_C_TAPE_FEATURE_*, READ's bit set once known: the driver is asked at the first
    // need); the target strings read, by their bytes' hash, with their features; and the driver's answers of whether a
    // callee's features are its caller's, by the two strings.
    uint64_t* sym_targets;
    uint32_t sym_inline_low;   // the lowest symbol whose inline-only mark a declaration took away since the
                               // declaration cache's record began (tape_cc_decl_begin): one before the record's own
                               // symbols isn't recorded, as the record holds its own symbols' alone (#4252)
    uint32_t target_unit;
    uint32_t function_features;
    uint64_t function_target;
    bool target_calls;         // a function has a target attribute: calls are looked at (tape_cc_target_call)
    bool sym_targets_used;     // tape_cc_target_record wrote to sym_targets[] (avoids per-unit memset, #4638)
    // Constant expressions' addresses whose offsets pass 32 bits (TAPE_VALUE_ADDR_WIDE, #3820): each offset, and the
    // count its value names; the one tape_cc_constant hands to the static initializer that takes it; and the
    // initializers' relocations of them, {offset: the relocation's index in its section's, sym: the section, addend:
    // the offset's high half}, which the object's relocations take (TapeCompiled.wide_relocs).
    uint32_t wide_offset_count;
    bool wide_pending;
    int64_t wide_pending_offset;
    // The functions whose calls are checked (BUSTER_TAPE_CALL_FORMAT, #3820), open-addressed by symbol (0: empty): each
    // one's format (kind | its index << 8 | the first data argument's << 16, 0xff: none) and nonnull parameters.
    uint32_t format_count;
    uint32_t transparent_types[4]; // the first members' types transparent unions' typedefs name (their parameters take
    uint32_t transparent_unions[4]; // any member's type), the unions and the typedefs' names, for tape_cc_qualifier_check
    uint32_t transparent_names[4];  // and tape_cc_transparent_spelling (#3820)
    uint32_t transparent_count;
    uint32_t unevaluated;      // sizeof's, _Alignof's or a _Generic's controlling operands open: an assignment, ++ or --
                               // there is -Wunevaluated-expression's (#3820)
    uint32_t typeof_unevaluated; // ... of those, typeof's operands (c_tape_typeof.c), whose effects clang doesn't question
    uint32_t typeof_ahead_depth; // tape_cc_typeof_ahead re-entering through an expression's typeof or _Generic association type: capped (24)
    // 1-entry cached pre-decoded flat-struct layout for tape_cc_init_struct_rows (#3743).
    uint32_t row_cache_type;
    uint32_t row_cache_mcount;
    uint32_t row_cache_stride;
    bool row_cache_ok;
    bool row_cache_all_scalar;
    TapeRowField row_cache_fields[64];
    // Hints' operands open (#4207): __builtin_assume's, and __builtin_expect's second argument. Their code isn't kept
    // (cc->dead counts them), but the diagnostics take them as evaluated, as clang's do; an effect there leaves
    // (tape_cc_hint_effect). `hinted` counts both, `expected` the second ones.
    uint32_t hinted;
    uint32_t expected;
    // BUSTER_TAPE_TYPE_VOLATILES while a hint's operand is open, else 0: a binary operator's one rare test takes a
    // volatile operand's type there (tape_cc_binary), whose read in place is an effect (#4196, #4207).
    uint32_t hint_volatiles;
    // Where a call's comma looks further (tape_expr_comma): at the value stack's end, or lower while a __builtin_expect's
    // first argument is being read, whose comma opens the second (tape_cc_argument_watch).
    TapeValue* argument_limit;
    uint32_t init_runtime;     // an automatic object's initializer stored a value that isn't a constant
    // The last automatic scalar's initializer's value and type, as tape_cc_init_store stored it: a constant's where
    // init_runtime is clear (the constant 0 for tape_cc_const_zero, #3820; a const local's value, #4252).
    uint32_t init_type;
    int64_t init_imm;
    uint64_t* init_spans;      // initializer walks' logs, [start, end) bit pairs (TapeInitTrack, tape_cc_init_log),
    uint8_t* init_kinds;       // and each entry's kind (BUSTER_TAPE_INIT_*)
    uint32_t init_span_count;
    uint32_t init_span_capacity;
    uint32_t init_kept;        // stores an override can't take back: a static object's address, a local's value with an
                               // effect
    uint32_t init_unions;      // designators that chose a union's member
    uint64_t* init_scratch;    // tape_cc_init_resolve's words
    uint64_t init_scratch_words;
    uint32_t declared_alignment;   // 1 once the unit declared an alignment (aligned, packed, _Alignas, #pragma pack): a
                                   // name's or a member's own may then differ from its type's (__alignof__, #3820)
    uint32_t atomic_alignment_limit; // the smallest file-scope aligned(N): a typedef's or a declaration's can underalign
    uint32_t function_alignment_limit; // the smallest aligned(N) in the function being made, for its own atomics alone
    uint32_t atomic_object_size;     // the widest atomic already emitted, so a later annotation cannot evade the handoff
    uint32_t underaligned_members;   // member accesses whose record or offset gives less than their type's alignment
                                     // (packed, #pragma pack): an atomic builtin reaching one leaves (tape_cc_member)
    uint32_t overaligned_locals;     // over-aligned locals declared so far (tape_cc_overaligned_local): the fortify check scans for them only then
    uint32_t* frame_idents;          // the identifiers bound to frame objects (a LOCAL of RBP, an IND_SLOT) since the function began, in
                                     // binding order, with repeats; an entry may be stale (a later bind or scope close changed it), so the
                                     // scans re-read each binding. The fortify check scans these, not every identifier
    uint32_t frame_count;            // the entries of frame_idents used
    // The function's const locals noted (TapeCC.const_locals, #4252), BUSTER_TAPE_CONST_LOCALS + 1 once they overflowed:
    // beside frame_count, whose reset at the function's start it shares (one store).
    uint32_t const_local_count;
    uint32_t frame_capacity;         // frame_idents' capacity (the identifier capacity: a function's frame bindings fit, else it overflows)
    bool frame_overflow;             // a frame binding did not fit in frame_idents: the scans visit every identifier instead
    // The provenance the fortify check reads (#4507), which pointer arithmetic folds away: the last constant step of a
    // frame address, from `step_from` to `step_to` (`step_valid`), and the last array a global's register address
    // decayed from (`decayed_sym` in `decayed_reg`). Stores on paths already taken, read only by the cold check: a stale
    // record can only make a unit leave.
    int32_t step_from;
    int32_t step_to;
    uint32_t decayed_sym;
    uint8_t decayed_reg;
    bool step_valid;

    // Identifiers the generator knows by name.
    uint32_t id_va_start;
    uint32_t id_va_end;
    uint32_t id_va_copy;
    uint32_t id_va_list;
    uint32_t id_expect;
    uint32_t id_alloca;
    uint32_t id_unreachable;
    uint32_t id_inff;
    uint32_t id_inf;
    uint32_t id_nanf;
    uint32_t id_nan;
    uint32_t id_huge_val;
    uint32_t id_huge_valf;
    uint32_t id_clz;
    uint32_t id_clzl;
    uint32_t id_clzll;
    uint32_t id_ctz;
    uint32_t id_ctzl;
    uint32_t id_ctzll;
    uint32_t id_popcount;
    uint32_t id_popcountl;
    uint32_t id_popcountll;
    uint32_t id_bswap16;
    uint32_t id_bswap32;
    uint32_t id_bswap64;
    uint32_t id_constant_p;
    uint32_t id_trap;
    uint32_t id_main;
    uint32_t id_c11_alignof;   // _Alignof's spelling, which a keyword's token data is
    uint32_t id_pretty_function;   // __PRETTY_FUNCTION__'s spelling, the same way (#4345)
    uint32_t id_bitint;            // _BitInt's spelling: it shares __int128's keyword kind, the kinds' byte being full (#4252)
    uint32_t id_bf16;              // __bf16's spelling: it shares _Float16's keyword kind (#4252)
    uint32_t id_memcpy;
    uint32_t id_memset;
    // The typedefs a library prototype names (#4383), interned before a piped front starts: the generator reads their
    // bindings by these ids and never looks a name up in the table the front grows.
    uint32_t id_file;
    uint32_t id_jmp_buf;
    uint32_t id_sigjmp_buf;
    uint32_t id_ucontext_t;
    uint32_t attribute_ids[128];
    uint32_t mode_ids[16];
    // libgcc's 128-bit helpers' symbols, 0 before a call (c_tape_i128.c), and how many the unit made: past the
    // builtin ids' block a preamble snapshot restores (c_tape_cache.c), and a unit with any takes no snapshot.
    uint32_t wide_helpers[48];
    uint32_t wide_helper_count;
    TapeArena* arena;
    uint32_t attr_cache_keys[256]; // inline L1D direct-mapped attribute lookup cache (#4637)
    uint8_t attr_cache_vals[256];

    // The objects with linkage whose declarations so far wrote _Alignas (#4749), their symbols, and their count: a later
    // declaration of one, or one that writes _Alignas itself, leaves the path, as C11 6.7.5p7 holds an object's
    // declarations to the same _Alignas (the full pipeline's check_input_alignment_inherit). Past the room, any
    // object's does.
    uint32_t alignas_syms[BUSTER_TAPE_ALIGNAS_SYMS];
    uint32_t alignas_count;
    TapeValue values[BUSTER_TAPE_VALUE_STACK];
    TapeOp ops[BUSTER_TAPE_OP_STACK];

    // What a unit that uses none of it never touches, after everything else so that nothing above moves.
    uint32_t vector_pending;   // vector_size attributes read and not yet applied by a typedef (tape_cc_declaration)
    // Code clang's -O0 doesn't emit (#4590, tape_cc_unreached_span): the statements no path reaches from a function's
    // entry (after a return, a jump or a noreturn call, a branch a constant condition never takes) and the internal
    // functions nothing emitted calls. Their code stays, but their relocations are dropped, so that the object refers to
    // nothing they name. While a span of such statements is open, its first text relocation's and fixup's indices plus 1.
    uint32_t unreached_relocs;
    uint32_t unreached_fixups;
    uint32_t unreached_drops;  // relocations and fixups dropped: the unit's end removes them (tape_cc_unreached_end)
    uint32_t unreached_calls;  // a dropped reference named an internal function (tape_cc_unreached_end's graph matters)
    uint32_t unreached_kept;   // nesting of the statements whose constant branches clang keeps (BUSTER_TAPE_REACH_KEPT)
    uint32_t unreached_condition; // the condition just read is a constant clang doesn't fold (tape_cc_condition)
    // Contraction (#4451): clang fuses a floating product and the sum or difference it is an operand of where the target
    // has FMA and contraction is on; the path doesn't, and leaves such a unit (tape_cc_fma_operands). Whether any place
    // of the value stack is marked, this statement, as one that may hold a product (tape_cc_fma_product).
    uint32_t fma_marked;
    uint32_t fma_pragma;       // a pragma that may set contraction was read (BUSTER_TAPE_FP_CONTRACT)
    uint64_t fma_marks[BUSTER_TAPE_VALUE_STACK / 64u];
    uint32_t fma_types[BUSTER_TAPE_VALUE_STACK]; // a marked place's product's type: a conversion since ends the mark
    // A value made from const objects' reads and constants whose value the path knows (#4252, tape_cc_fold_note): at
    // the value stack's first BUSTER_TAPE_FOLD_PLACES places, its value, register and type, which the value there must
    // still have; a conversion's check reads it as clang folds it (#4584).
    uint64_t fold_marks;
    int64_t fold_x;            // a binary operator's operands' values, where fold_both says the path knew both
    int64_t fold_y;
    bool fold_both;
    int64_t fold_values[BUSTER_TAPE_FOLD_PLACES];
    uint32_t fold_types[BUSTER_TAPE_FOLD_PLACES];
    uint8_t fold_regs[BUSTER_TAPE_FOLD_PLACES];
    // The last floating product made (tape_cc_binary_float): its instruction's place in .text and its relocations'
    // (before and after it), the value stack's place and register of its result, its other operand (as the
    // instruction read it); and, for the operator about to apply, which operand to fuse with it (1 left, 2 right; 3 the
    // left one made again from its operands' sources, tape_cc_fma_again).
    uint32_t fma_at;
    uint32_t fma_end;
    uint32_t fma_relocs_at;
    uint32_t fma_relocs_end;
    uint32_t fma_slot;
    uint32_t fma_reg;
    uint32_t fma_fuse;
    uint32_t fma_effects;      // the unit's effects (tape_cc_init_effects) when the product was made
    TapeValue fma_b;
    TapeValue fma_a_source;    // the product's operands as they were before the instruction loaded them
    TapeValue fma_b_source;
    uint32_t used_symbol_count; // symbols declared with the used attribute, which clang emits whatever names them
    uint32_t used_symbols[BUSTER_TAPE_USED_SYMBOLS];
    // In a link's unit (CTapeRequest.linked), the symbols whose addresses were discarded while the object neither
    // defined nor referred to them (tape_cc_keep_symbol); the unit's end leaves if one stayed so.
    uint32_t discarded_count;
    uint32_t discarded[BUSTER_TAPE_DISCARDED_MAX];
    uint32_t pack;             // #pragma pack's packing from here on: 1, 2, 4, 8, 16, or 0 for none (TAPE_PRAGMA_PACK)
    // #pragma weak (#4248, tape_cc_pragma_weak): the names it named before any file-scope declaration (made weak by their
    // first, tape_cc_weak_declared), and ALIAS = TARGET's pairs of identifiers, bound at the unit's end (tape_cc_weak_end).
    uint32_t weak_name_count;
    uint32_t weak_alias_count;
    uint32_t weak_names[16];
    TapeWeakAlias weak_aliases[16];
    uint32_t weak_clones;      // the clones made so far: each alias's order among them (tape_cc_weak_clone)
    uint32_t symbol_hooks;     // nonzero once #pragma weak, GCC visibility, a weakref or a library builtin (BUSTER_TAPE_HOOK_PRAGMAS), or an inline
                               // declaration's (BUSTER_TAPE_HOOK_INLINE), looks at each declaration with linkage:
                               // tape_cc_declared_first's and _again's one test
    // The library builtins' symbols (`__builtin_memset`'s memset, tape_cc_builtin_library, #4253): those made before
    // the library function was declared carry its name in TapeObjSym.name.
    uint32_t library_builtin_count;
    uint32_t library_builtins[8];
    // The floating-point pragmas (#4248, tape_cc_pragma_fp): whether the window's first token stands at a block's start
    // (tape_cc_refill's look back, for tape_cc_block_start's past it), and the states float_control(push) kept.
    bool window_block_start;
    uint32_t fp_depth;
    uint8_t fp_stack[16];
    uint8_t fp_used;           // a pragma changed the state: 1, and 2 too where it was file scope's, after which an
                               // intrinsic header's function (TAPE_RAW_FUNC) leaves
    bool nonnull;              // inside a #pragma clang assume_nonnull region: a function's type or a typedef leaves
    uint8_t visibility;        // #pragma GCC visibility's pushed BUSTER_TAPE_VISIBILITY_*, 0 for none (#4248)
    bool visibility_used;      // a visibility was pushed: tape_cc_pragma_visibility_apply looks at each declaration
    uint16_t sec_huge_mask;    // bitmask of sections + cc tables promoted to 2 MB huge pages past 1.5 MB (#3743)
    uint32_t complex_syms[6];  // lazy libgcc complex helper symbols: __mul{s,d,x}c3, __div{s,d,x}c3 (#4596)
    uint32_t visibility_depth;
    uint8_t visibility_stack[16];
    // Static nodebug functions' bodies, set aside as tokens at their definitions and compiled at the unit's end
    // where something used them (tape_cc_defer, tape_cc_deferred_run): clang's intrinsic headers define thousands.
    TapeDeferred* deferred;
    uint32_t deferred_count;
    uint32_t deferred_capacity;
    uint8_t* deferred_kinds;   // the bodies' tokens, one after another
    uint32_t* deferred_data;
    uint32_t deferred_used;
    uint32_t deferred_token_capacity;
    uint32_t* deferred_names;  // their parameters' names, one after another
    uint32_t deferred_names_used;
    uint8_t* deferred_body_kinds; // the body being compiled, with its end (TAPE_EOF) and the window's padding
    uint32_t* deferred_body_data;
    uint8_t* deferred_body_pairs;
    uint8_t* raw_func_kinds;   // scratch buffer for on-demand lex+expand of a single TAPE_RAW_FUNC
    uint32_t* raw_func_data;
    uint32_t raw_funcs_visible; // lexical visibility watermark in Tape.raw_funcs
    uint32_t vector_types[TAPE_BASIC_COUNT][3]; // the operators' vector types by element and size (c_tape_vector.c)
    uint32_t bitint_types[2][129]; // _BitInt(N)'s types by signedness (0 signed) and N, made once (c_tape_bitint.c)
    uint32_t half_types[2];        // _Float16's and __bf16's types, made once (TAPE_CLASS_HALF, #4252)
    uint32_t vectors_made;     // vector types made (tape_cc_vector_make): none, and no record holds a vector
    // The x86 builtins bound by their rows (#4252, c_tape_vector.c's tape_cc_x86_bind): made at the first one. And the
    // last function with a compound literal that holds a vector, as its function_start + 1: clang folds an operation of
    // constant vectors, and what its value then says (-Wconstant-conversion, -Warray-bounds) the path doesn't know.
    struct TapeX86Bound* x86_bound;
    uint32_t x86_bound_count;
    // Where clang may know a const vector no value's mark says (BUSTER_TAPE_VALUE_KNOWN, #4252): the function (its
    // start plus 1) that declared a const array or record holding vectors with an initializer it may know, and whether
    // the unit declared a static one; and the marked values stored so far, which a declaration's initializer counts.
    uint32_t vector_const_function;
    uint32_t vector_const_unit;
    uint32_t vector_known_stored;
    // A narrowing conversion that took its shuffle's other operand and selectors (tape_cc_vector_narrowing): the value
    // stack's place of its value plus 1, which the shuffle takes as its own; 0 for none.
    uint32_t vector_narrowed;
    // Packed records' members whose type wants more alignment than packing gives (#4109): the records made where
    // warnings are on (none, and a member access looks for nothing), the last member access's value where it is such a
    // member (TAPE_VALUE_NONE otherwise, tape_cc_member_packed), and the packed views of the types such a member's
    // members have (tape_cc_packed_view_of).
    uint32_t packed_records;
    TapeValue misaligned;
    uint32_t packed_view_count;
    uint32_t packed_view_bases[8];
    uint32_t packed_views[8];
    // Compound literals and statement expressions open in the expression (c_tape_cc.c's tape_cc_compound_*,
    // tape_cc_stmt_expr_*): frames of the expression engine, so that nothing recurses.
    TapeCompound compounds[BUSTER_TAPE_COMPOUND_OPEN];
    uint32_t compound_count;
    TapeInitFrame* compound_frames; // BUSTER_TAPE_COMPOUND_FRAMES, from the first literal
    uint32_t compound_frame_count;
    TapeStmtExpr stmt_exprs[BUSTER_TAPE_STMT_EXPR_OPEN];
    uint32_t stmt_expr_count;
    // Types of typeof's operands and __auto_type's initializers, read ahead of their specifiers (c_tape_typeof.c): a
    // ring, its newest at typeof_count - 1.
    TapeTypeof typeofs[BUSTER_TAPE_TYPEOFS];
    uint32_t typeof_count;
    // The names an __auto_type declaration declares while its initializers are read ahead (tape_cc_auto_type_mark): each
    // bound to a mark the engine leaves at, the binding it had kept here to be put back. A stack, newest last.
    TapeValue auto_type_saved[BUSTER_TAPE_AUTO_TYPE_MARKS];
    uint32_t auto_type_names[BUSTER_TAPE_AUTO_TYPE_MARKS];
    uint32_t auto_type_marked;
    // Where the specifier reader last left for a typeof or an __auto_type whose type isn't known (UINT32_MAX for one
    // after other type specifiers), and in which window: the token tape_cc_typeof_retry reads ahead.
    uint32_t typeof_wanted_at;
    uint32_t typeof_wanted_window;
    uint32_t typeof_named;       // typeofs of a name the specifier reader took where they were (c_tape_typeof.c)
    uint32_t windows;          // the windows tape_cc_refill has moved to: a declaration's tokens still where they were
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    uint32_t decl_rec_ridx;
    bool decl_rec_active;
    uint64_t typedef_bloom[64]; // 4096-bit monotonic L1D bloom filter of file-scope typedef name hashes
#endif
#if BUSTER_TAPE_CACHE
    CTapeLaneCache* lane_cache;
    uint32_t census_marked_count;
    uint32_t census_marked[12]; // exact ids marked with BUSTER_TAPE_CENSUS_SPECIAL for O(1) cached reset (#4638)
#endif
    // The fixed tables of the fields above (asm labels, forward enums and typedefs, static locals, dotted labels, the
    // target cache, wide offsets, checked calls), here so that a unit that uses none of them writes no page of them:
    // the state's pages it writes are its first fields' and the stacks' (#3820).
    TapeAsmLocal asm_locals[BUSTER_TAPE_ASM_LOCALS];
    uint32_t forward_enums[BUSTER_TAPE_FORWARD_ENUMS];
    uint32_t forward_typedefs[BUSTER_TAPE_FORWARD_TYPEDEFS];
    uint32_t local_statics[2u * BUSTER_TAPE_LOCAL_STATICS];
    uint32_t dotted_labels[BUSTER_TAPE_DOTTED_LABELS];
    uint32_t target_hashes[BUSTER_TAPE_TARGET_CACHE];
    uint32_t target_answers[BUSTER_TAPE_TARGET_CACHE];
    uint32_t target_pair_callers[BUSTER_TAPE_TARGET_CACHE];
    uint32_t target_pair_callees[BUSTER_TAPE_TARGET_CACHE];
    uint8_t target_pair_answers[BUSTER_TAPE_TARGET_CACHE];
    int64_t wide_offsets[BUSTER_TAPE_WIDE_OFFSETS];
    uint32_t wide_owners[BUSTER_TAPE_WIDE_OFFSETS];
    TapeReloc wide_relocs[BUSTER_TAPE_WIDE_OFFSETS];
    // Symbols declared with the error or warning attribute (#4744), each plus one: their direct calls leave
    // (tape_cc_call), as clang diagnoses them where an object is emitted.
    uint32_t diagnose_syms[16];
    uint32_t diagnose_count;
    uint32_t format_syms[BUSTER_TAPE_CALL_TABLE];
    uint32_t format_marks[BUSTER_TAPE_CALL_TABLE];
    uint32_t format_nonnull[BUSTER_TAPE_CALL_TABLE];
    // Conditionals of string literals as a printf's or a scanf's format (tape_cc_format_arms): the first arms that are
    // one, each from its colon to its join; the literals of the last conditional that joined only literals or such
    // conditionals (`format_set`: each one's offset among the strings and its type), the value that is its result by
    // its place among the values and the code's end at its join; and the set a call's format argument is, for the
    // call whose callee's value is `format_arms_callee - 1`.
    uint32_t builtin_made_zeros; // a builtin's call's marks, as a function's call has them (tape_cc_call)
    uint32_t cpu_model_syms[2]; // __cpu_model and __cpu_features2, each from its first use (tape_cc_builtin_cpu_supports)
    struct TapePlaced* placed; // the symbols a section, constructor or destructor attribute placed (tape_cc_placed, #4252)
    uint32_t placed_count;
    // #pragma clang section's text (#4252): its string's index (Tape.strings) from 1, or 0; and the section of the
    // function being compiled, its attribute's or the pragma's at its definition (tape_cc_function_place), whose code
    // goes there at its end (tape_cc_function_move).
    uint32_t text_section;
    uint32_t function_section;
    // Whether a call of a function the unit defined already is its displacement in .text, without a relocation: not
    // under -fPIC, nor in a function bound for another section (tape_cc_function_place, #4252).
    bool direct_calls;
    uint32_t rare_count;       // the records of rarer attributes (TapeAttributes.rare, #4252), the unit's
    struct TapeRareAttributes* rare;
    uint32_t format_arm_top;
    uint32_t format_arm_stack[BUSTER_TAPE_FORMAT_ARMS * 2u];
    uint32_t format_set_count;
    uint32_t format_set_index;
    uint32_t format_set_here;
    uint32_t format_set[BUSTER_TAPE_FORMAT_ARMS * 2u];
    uint32_t format_arms_callee;
    uint32_t format_arms_count;
    uint32_t format_arms[BUSTER_TAPE_FORMAT_ARMS * 2u];
    // The function's const locals (TapeConstLocal, #4252; TapeCC.const_local_count noted).
    // A naked function's (#4252, tape_cc_naked_begin): where its code starts, its templates' bytes (c_tape_asm.c), and
    // 1 until its first asm statement takes back the code before it.
    uint32_t naked_start;
    uint32_t naked_bytes;
    uint32_t naked_rewind;
    TapeConstLocal const_locals[BUSTER_TAPE_CONST_LOCALS];
    // The function's const aggregates' members (#4252), from its first note on (tape_cc_const_local_note restarts them).
    TapeConstMember const_members[BUSTER_TAPE_CONST_MEMBERS];
    uint32_t const_member_count;
    struct TapeCleanups* cleanups; // the cleanup attribute's state, from a unit's first one (c_tape_cleanup.c)
    struct TapePretty* pretty;     // __PRETTY_FUNCTION__'s printer, from a unit's first one (c_tape_pretty.c)
#if BUSTER_TAPE_DWARF
    // -g's (c_tape_dwarf.c). Beside kinds and data: each token's line and file, the window's or a set-aside run's.
    const uint32_t* lines;
    const uint16_t* line_files;
    uint32_t* replay_lines;
    uint16_t* replay_files;
    struct TapeDwarf* dwarf;
#endif
#if BUSTER_TAPE_REPORT
    // The reporting variant's (c_tape_report.c): what the unit has said, and whether the full expression being
    // compiled has something to say at its end.
    struct TapeReport* report;
    uint32_t report_pending;
    uint32_t report_str_plus_count;
    uint32_t report_str_plus_types[8];
#endif
    // Variable length arrays (c_tape_vla.c, #4244): their state, made at a unit's first; a parameter's array suffix:
    // the names of the parameters before it in its list.
    struct TapeVlas* vlas;
    const uint32_t* vla_names;
    uint32_t vla_name_count;
#if BUSTER_TAPE_WALL
    // The -Wall variant's (c_tape_wall.c): the names' words, the statics, the for statements open.
    struct TapeWall* wall;
#endif
    TapeLiteralSlot literal_sets[1u << BUSTER_TAPE_LITERAL_SET_BITS][2];
#if !BUSTER_TAPE_DWARF
    // What a push on the full stack of open statements writes (tape_cc_control_push), which nothing reads: the unit's
    // own, as several units compile at once on a command's lanes (#3817). The unit with debug information keeps its
    // own in TapeDwarf.
    TapeControl control_overflow;
#endif
    // Cold, at the end: the in-scope over-aligned locals (tape_cc_overaligned_local), outermost first, for the labels
    // in their scope (tape_cc_aligned_labels, #4252).
    uint32_t aligned_local_count;
    struct TapeAlignedLocal
    {
        int32_t slot;          // its address's slot
        int32_t room;          // its room's start
        uint32_t align;
        uint32_t undo;         // its binding's undo, counted from 1
    } aligned_locals[BUSTER_TAPE_ALIGNED_LOCALS];
};

// A value's 16 bytes moved whole (see tape_expr_push_ident for why not by fields).
static inline __attribute__((always_inline)) void tape_value_copy(TapeValue* to, const TapeValue* from)
{
    _mm_storeu_si128((__m128i*)to, _mm_loadu_si128((const __m128i*)from));
}

// The unit leaves the path: the first reason stays. Every loop of the generator ends on it or goes on consuming
// tokens to the unit's end, so nothing else is needed to stop.
static __attribute__((noinline, cold)) void tape_cc_bail(TapeCC* cc, const char* reason)
{
    if (cc->bail == NULL)
    {
        cc->bail = reason;
    }
}

// The unit leaves for what the full pipeline only warns of, unless -w turned the warnings off (CTapeRequest.quiet):
// the full pipeline is silent then too, and the unit stays. An error's check calls tape_cc_bail, and so does one whose
// reason holds an error beside a warning (a pointer's conversion: -Wpointer-sign with -Wincompatible-pointer-types,
// which -w keeps).
static __attribute__((noinline, cold)) void tape_cc_bail_warning(TapeCC* cc, const char* reason)
{
    if (!cc->request->quiet)
    {
        tape_cc_bail(cc, reason);
    }
}

// A leave for a default warning of the families `families` (BUSTER_C_TAPE_QUIET_*, #4733): none where the command can
// print none of them (-w, -Wno-everything, a -Wno-NAME of each: CTapeRequest.quiet_families).
static inline bool tape_cc_printable(const TapeCC* cc, uint32_t families)
{
    return !cc->request->quiet && (cc->request->quiet_families & families) != families;
}

static __attribute__((noinline, cold)) void tape_cc_bail_quiet(TapeCC* cc, uint32_t families, const char* reason)
{
    if (tape_cc_printable(cc, families))
    {
        tape_cc_bail(cc, reason);
    }
}

#if BUSTER_TAPE_REPORT
// The reporting variant's (c_tape_report.c): the full expression being compiled has a shift or string+int to say,
// and what a full expression says at its end.
typedef struct TapeReport TapeReport;
static void tape_report_pending(TapeCC* cc, uint32_t token, uint32_t left, uint32_t right);
static void tape_report_string_plus_pending(TapeCC* cc, uint32_t bare_type);
static void tape_report_expression(TapeCC* cc, uint32_t start, uint32_t end);
#endif

static inline uint32_t tape_cc_here(const TapeCC* cc)
{
    return (uint32_t)(cc->cp - cc->text);
}

static inline uint32_t tape_cc_label_find(const TapeCC* cc, uint32_t ident)
{
    uint32_t found = UINT32_MAX;
    const uint32_t count = cc->label_count;
    if (count != 0)
    {
        const uint32_t* const label_ids = cc->label_idents;
        const __m512i needle = _mm512_set1_epi32((int32_t)ident);
        for (uint32_t i = 0; i < count; i += 16u)
        {
            const uint32_t rem = count - i;
            const __mmask16 k = rem >= 16u ? (__mmask16)0xffffu : (__mmask16)((1u << rem) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi32(k, label_ids + i);
            const __mmask16 hit = _mm512_mask_cmpeq_epi32_mask(k, v, needle);
            if (hit != 0)
            {
                found = i + (uint32_t)_tzcnt_u32((uint32_t)hit);
                break;
            }
        }
    }
    return found;
}

// ---------------------------------------------------------------------------------------------------------------------
// Instructions. An opcode word: the opcode's byte, with BUSTER_TAPE_X_* for what goes around it.

#define BUSTER_TAPE_X_0F      0x0100u // the 0F escape
#define BUSTER_TAPE_X_66      0x0200u // a mandatory prefix: 66,
#define BUSTER_TAPE_X_F3      0x0400u // F3,
#define BUSTER_TAPE_X_F2      0x0600u // or F2
#define BUSTER_TAPE_X_W       0x0800u // REX.W
#define BUSTER_TAPE_X_BYTE    0x1000u // the reg field names a byte register (sil, dil need a REX)
#define BUSTER_TAPE_X_BYTE_RM 0x2000u // the rm field names a byte register
#define BUSTER_TAPE_X_VEX     0x4000u // VEX.128 in place of the prefix, REX and 0F (an SSE move's twin; vvvv unused)

// The bytes before an instruction's ModRM. With BUSTER_TAPE_X_VEX, an 0F-map SSE instruction's VEX.128 twin (#5118):
// the mandatory prefix in VEX.pp, REX's bits inverted in VEX.R, X and B, vvvv 1111. A legacy SSE write keeps its
// destination's bits above 127, which Sapphire, Emerald and Granite Rapids make cost about 100 cycles an instruction
// while ymm0 to ymm15's upper halves are dirty (37 ns against 0.16 on an Emerald Rapids VM); the VEX twin zeroes them
// and costs nothing more. The two-byte form (C5) where REX.W, X and B are clear, the three-byte one (C4) otherwise.
// Either is at most the legacy head's four bytes with the opcode.
static inline uint8_t* tape_x_head(uint8_t* p, uint32_t op, uint32_t reg, uint32_t index, uint32_t base)
{
    static const uint8_t prefixes[4] = { 0, 0x66, 0xf3, 0xf2 };
    const uint32_t prefix = (op >> 9) & 3u;
    if ((op & BUSTER_TAPE_X_VEX) != 0)
    {
        const uint32_t w = (op >> 11) & 1u;
        const uint32_t r = ((~reg >> 3) & 1u) << 7;
        if (w == 0 && (index >> 3) == 0 && (base >> 3) == 0)
        {
            p[0] = 0xc5;
            p[1] = (uint8_t)(r | 0x78u | prefix);
            p += 2;
        }
        else
        {
            p[0] = 0xc4;
            p[1] = (uint8_t)(r | (((~index >> 3) & 1u) << 6) | (((~base >> 3) & 1u) << 5) | 0x01u);
            p[2] = (uint8_t)((w << 7) | 0x78u | prefix);
            p += 3;
        }
    }
    else
    {
        p[0] = prefixes[prefix];
        p += prefix != 0;
        const uint32_t rex = 0x40u | (((op >> 11) & 1u) << 3) | ((reg >> 3) << 2) | ((index >> 3) << 1) | (base >> 3);
        const bool need = rex != 0x40u || ((op & BUSTER_TAPE_X_BYTE) != 0 && reg >= 4u) || ((op & BUSTER_TAPE_X_BYTE_RM) != 0 && base >= 4u);
        p[0] = (uint8_t)rex;
        p += need;
        p[0] = 0x0f;
        p += (op >> 8) & 1u;
    }
    p[0] = (uint8_t)op;
    return p + 1;
}

// op reg, rm (both registers).
static inline void tape_x_rr(TapeCC* cc, uint32_t op, uint32_t reg, uint32_t rm)
{
    uint8_t* const p = cc->cp;
    if (__builtin_expect((op & 0x0600u) == 0, 1))
    {
        // No mandatory prefix: the instruction as one word, the escape and a REX shifted in front where they are needed.
        const uint32_t rex = 0x40u | ((op >> 8) & 8u) | ((reg >> 3) << 2) | (rm >> 3);
        const uint32_t need = rex != 0x40u || ((op & BUSTER_TAPE_X_BYTE) != 0 && reg >= 4u) || ((op & BUSTER_TAPE_X_BYTE_RM) != 0 && rm >= 4u);
        const uint32_t escape = (op >> 8) & 1u;
        uint32_t word = (op & 0xffu) | ((0xc0u | ((reg & 7u) << 3) | (rm & 7u)) << 8);
        word = escape ? (word << 8) | 0x0fu : word;
        word = need ? (word << 8) | rex : word;
        memcpy(p, &word, 4);
        cc->cp = p + need + escape + 2u;
    }
    else
    {
        uint8_t* q = tape_x_head(p, op, reg, 0, rm);
        q[0] = (uint8_t)(0xc0u | ((reg & 7u) << 3) | (rm & 7u));
        cc->cp = q + 1;
    }
}

// A home (#3820): a local whose object is a callee-saved register (rbx, r12 to r15), named by a LOCAL value whose
// register is that one. No other operand has one of them for a base.
#define BUSTER_TAPE_HOME_REGISTERS ((1u << TAPE_RBX) | (1u << 12) | (1u << 13) | (1u << 14) | (1u << 15))

#ifdef BUSTER_TAPE_HOME_CHECK
// A check build's: a home's register encoded as a memory operand's base.
#define BUSTER_TAPE_HOME_MISUSE(cc, base, direct) ((cc)->home_misuse |= ((BUSTER_TAPE_HOME_REGISTERS >> (base)) & 1u) & ((direct) ^ 1u))
#else
#define BUSTER_TAPE_HOME_MISUSE(cc, base, direct) ((void)0)
#endif

// op reg, [base + disp], with a mandatory prefix or a base that needs a SIB byte; or op reg, base itself where `direct`
// (a home, whose object is its register).
static __attribute__((noinline)) void tape_x_rb_slow(TapeCC* cc, uint32_t op, uint32_t reg, uint32_t base, int32_t disp, uint32_t direct)
{
    BUSTER_TAPE_HOME_MISUSE(cc, base, direct);
    uint8_t* p = tape_x_head(cc->cp, op, reg, 0, base);
    const uint32_t sib = (uint32_t)((base & 7u) == 4u) & (direct ^ 1u);
    const bool none = disp == 0 && (base & 7u) != 5u;
    const bool small = disp == (int32_t)(int8_t)disp;
    const uint32_t mod = (none ? 0u : (small ? 1u : 2u)) | (direct * 3u);
    p[0] = (uint8_t)((mod << 6) | ((reg & 7u) << 3) | (base & 7u));
    p[1] = 0x24;
    p += 1 + sib;
    memcpy(p, &disp, 4);
    cc->cp = p + ((none ? 0u : (small ? 1u : 4u)) & (direct - 1u));
}

// op reg, [base + disp]. No branch but the one to the rare encodings: the instruction is built as one
// word of at most eight bytes (REX, escape, opcode, ModRM, displacement), each optional part shifted in.
// tape_x_rb's instruction where it has no mandatory prefix and its base isn't rsp or r12 (or is a home's register, and
// `direct`): built as one word.
static inline __attribute__((always_inline)) void tape_x_rb_any(TapeCC* cc, uint32_t op, uint32_t reg, uint32_t base, int32_t disp, uint32_t direct)
{
    BUSTER_TAPE_HOME_MISUSE(cc, base, direct);
    uint8_t* p = cc->cp;
    const uint32_t rex = 0x40u | ((op >> 8) & 8u) | ((reg >> 3) << 2) | (base >> 3);
    const uint32_t need = (uint32_t)(rex != 0x40u) | ((op >> 12) & (reg >> 2) & 1u);
    // The REX byte and the escape are each written where they would go and kept by stepping past them.
    p[0] = (uint8_t)rex;
    p += need;
    p[0] = 0x0f;
    p += (op >> 8) & 1u;
    const uint32_t none = (uint32_t)(disp == 0) & (uint32_t)((base & 7u) != 5u);
    const uint32_t small = disp == (int32_t)(int8_t)disp;
    const uint32_t mod = (none ? 0u : 2u - small) | (direct * 3u);
    const uint32_t disp_bytes = (none ? 0u : 4u - 3u * small) & (direct - 1u);
    const uint64_t word = ((uint64_t)(uint32_t)disp << 16) | (((mod << 6) | ((reg & 7u) << 3) | (base & 7u)) << 8) | (op & 0xffu);
    memcpy(p, &word, 8);
    cc->cp = p + 2u + disp_bytes;
}

// Whether a LOCAL or IND operand is a home: its register is one of theirs (#3820). These two are macros: the compile's
// count (G2) counts each call of a function, and they run for most operands.
#define BUSTER_TAPE_X_HOME(m) ((BUSTER_TAPE_HOME_REGISTERS >> (m)->reg) & 1u)

// op reg, a local whose instruction has no mandatory prefix: [rbp + disp], or its home's register itself (a LOCAL's
// register is rbp or a home's). tape_x_rb_any's word, without what another base asks: rbp always has a displacement,
// and whether the operand is the register is one compare.
static inline __attribute__((always_inline)) void tape_x_rb_local(TapeCC* cc, uint32_t op, uint32_t reg, uint32_t base, int32_t disp)
{
    const uint32_t direct = (uint32_t)(base != TAPE_RBP);
    BUSTER_TAPE_HOME_MISUSE(cc, base, direct);
    uint8_t* p = cc->cp;
    const uint32_t rex = 0x40u | ((op >> 8) & 8u) | ((reg >> 3) << 2) | (base >> 3);
    const uint32_t need = (uint32_t)(rex != 0x40u) | ((op >> 12) & (reg >> 2) & 1u);
    p[0] = (uint8_t)rex;
    p += need;
    p[0] = 0x0f;
    p += (op >> 8) & 1u;
    const uint32_t small = disp == (int32_t)(int8_t)disp;
    const uint32_t mod = ((2u - small) | (0u - direct)) & 3u;
    const uint32_t disp_bytes = (4u - 3u * small) & (direct - 1u);
    const uint64_t word = ((uint64_t)(uint32_t)disp << 16) | (((mod << 6) | ((reg & 7u) << 3) | (base & 7u)) << 8) | (op & 0xffu);
    memcpy(p, &word, 8);
    cc->cp = p + 2u + disp_bytes;
}

#define BUSTER_TAPE_X_LOCAL(cc, op, target, value) tape_x_rb_local((cc), (op), (target), (value)->reg, (value)->disp)

static inline void tape_x_rb(TapeCC* cc, uint32_t op, uint32_t reg, uint32_t base, int32_t disp)
{
    if (__builtin_expect((uint32_t)((op & 0x0600u) != 0) | (uint32_t)((base & 7u) == 4u), 0))
    {
        tape_x_rb_slow(cc, op, reg, base, disp, 0);
    }
    else
    {
        tape_x_rb_any(cc, op, reg, base, disp, 0);
    }
}

static void tape_cc_keep_symbol(TapeCC* cc, uint32_t index);

static __attribute__((noinline)) void tape_x_global(TapeCC* cc, uint32_t op, uint32_t reg, uint32_t sym, int64_t addend, uint32_t type)
{
    uint8_t* p = tape_x_head(cc->cp, op, reg, 0, 0);
    p[0] = (uint8_t)(((reg & 7u) << 3) | 5u);
    memset(p + 1, 0, 4);
    if (cc->dead == 0)
    {
        tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, (uint64_t)(p + 1 - cc->text), sym, addend, type);
    }
    else if (cc->hinted != 0)
    {
        // A hint's operand, whose code isn't kept (#4207): a link's unit keeps the symbol the full pipeline refers to.
        tape_cc_keep_symbol(cc, sym);
    }
    cc->cp = p + 5;
}

// op reg, m: m is LOCAL, IND or GLOBAL. `tail` counts the instruction's bytes after the operand (an immediate's),
// which a pc-relative operand's addend needs.
// Flattened single out-of-line slow path for globals, indexed operands, SIB bases, and mandatory-prefix instructions.
static __attribute__((noinline)) void tape_x_rm_other(TapeCC* cc, uint32_t op, uint32_t reg, const TapeValue* m, uint32_t tail)
{
    if (m->kind == TAPE_VALUE_LOCAL || m->kind == TAPE_VALUE_IND)
    {
        if (m->index == 0)
        {
            const uint32_t base = m->reg;
            const int32_t disp = m->disp;
            const uint32_t direct = BUSTER_TAPE_X_HOME(m);
            BUSTER_TAPE_HOME_MISUSE(cc, base, direct);
            uint8_t* p = tape_x_head(cc->cp, op, reg, 0, base);
            const uint32_t sib = (uint32_t)((base & 7u) == 4u) & (direct ^ 1u);
            const bool none = disp == 0 && (base & 7u) != 5u;
            const bool small = disp == (int32_t)(int8_t)disp;
            const uint32_t mod = (none ? 0u : (small ? 1u : 2u)) | (direct * 3u);
            p[0] = (uint8_t)((mod << 6) | ((reg & 7u) << 3) | (base & 7u));
            p[1] = 0x24;
            p += 1 + sib;
            memcpy(p, &disp, 4);
            cc->cp = p + ((none ? 0u : (small ? 1u : 4u)) & (direct - 1u));
        }
        else
        {
            const uint32_t index = m->index & 15u;
            const uint32_t scale = (m->index >> 4) & 3u;
            const uint32_t base = m->reg;
            const int32_t disp = m->disp;
            uint8_t* p = tape_x_head(cc->cp, op, reg, index, base);
            const bool none = disp == 0 && (base & 7u) != 5u;
            const bool small = disp == (int32_t)(int8_t)disp;
            const uint32_t mod = none ? 0u : (small ? 1u : 2u);
            p[0] = (uint8_t)((mod << 6) | ((reg & 7u) << 3) | 4u);
            p[1] = (uint8_t)((scale << 6) | ((index & 7u) << 3) | (base & 7u));
            memcpy(p + 2, &disp, 4);
            cc->cp = p + 2 + (none ? 0 : (small ? 1 : 4));
        }
    }
    else if (__builtin_expect(m->kind == TAPE_VALUE_GLOBAL, 1))
    {
        tape_x_global(cc, op, reg, m->sym, (int64_t)m->disp - 4 - (int64_t)tail, R_X86_64_PC32);
    }
    else
    {
        // No object (a constant, a register's value) or one not made ready (TAPE_VALUE_IND_SLOT): its `sym` is no
        // symbol's index, so nothing is written and the unit leaves (#4676, #4678).
        tape_cc_bail(cc, "an operand that isn't an object the instruction can address");
    }
}

static inline void tape_x_rm(TapeCC* cc, uint32_t op, uint32_t reg, const TapeValue* m, uint32_t tail)
{
    // A local is the object at [rbp + disp] and carries rbp as its register, so it and an object through a
    // pointer are one case here. Everything that sends an operand the other way is gathered into one word and
    // tested once: which kind an operand is, and whether its base is rsp or r12, follow no pattern a jump for each
    // could learn (five jumps here were 20 K of a compile's mispredicted branches).
    // A home's register is its object: r12's needs no SIB byte then (#3820).
    const uint32_t kind_other = ((((1u << TAPE_VALUE_LOCAL) | (1u << TAPE_VALUE_IND)) >> m->kind) & 1u) ^ 1u;
    const uint32_t home = BUSTER_TAPE_X_HOME(m);
    const uint32_t base_other = (((((uint32_t)m->reg & 7u) ^ 4u) - 1u) >> 31) & (home ^ 1u);
    const uint32_t other = kind_other | (uint32_t)m->index | (op & 0x0600u) | base_other;
    if (__builtin_expect(other == 0, 1))
    {
        tape_x_rb_any(cc, op, reg, m->reg, m->disp, home);
    }
    else
    {
        tape_x_rm_other(cc, op, reg, m, tail);
    }
}

static inline void tape_x_byte(TapeCC* cc, uint32_t byte)
{
    cc->cp[0] = (uint8_t)byte;
    cc->cp += 1;
}

static inline void tape_x_imm8(TapeCC* cc, int32_t value)
{
    cc->cp[0] = (uint8_t)value;
    cc->cp += 1;
}

static inline void tape_x_imm32(TapeCC* cc, int32_t value)
{
    memcpy(cc->cp, &value, 4);
    cc->cp += 4;
}

// mov reg, imm: the shortest of xor, the 32-bit move, the sign-extended one and the 64-bit one. Flags are kept
// (no xor) where `keep_flags`.
static void tape_x_mov_ri(TapeCC* cc, uint32_t reg, int64_t value, bool keep_flags)
{
    if (value == 0 && !keep_flags)
    {
        tape_x_rr(cc, 0x31, reg, reg);
    }
    else if (value == (int64_t)(uint32_t)value)
    {
        uint8_t* const p = cc->cp;
        const uint32_t high = reg >> 3;
        uint64_t word = ((uint64_t)(uint32_t)value << 8) | (0xb8u | (reg & 7u));
        word = high ? (word << 8) | 0x41u : word;
        memcpy(p, &word, 8);
        cc->cp = p + 5u + high;
    }
    else if (value == (int64_t)(int32_t)value)
    {
        tape_x_rr(cc, 0xc7 | BUSTER_TAPE_X_W, 0, reg);
        tape_x_imm32(cc, (int32_t)value);
    }
    else
    {
        uint8_t* p = cc->cp;
        p[0] = (uint8_t)(0x48u | (reg >> 3));
        p[1] = (uint8_t)(0xb8u | (reg & 7u));
        memcpy(p + 2, &value, 8);
        cc->cp = p + 10;
    }
}

// The eight arithmetic operations that share an encoding, by their number in it.
enum
{
    TAPE_ALU_ADD = 0,
    TAPE_ALU_OR = 1,
    TAPE_ALU_AND = 4,
    TAPE_ALU_SUB = 5,
    TAPE_ALU_XOR = 6,
    TAPE_ALU_CMP = 7
};

// op reg, imm (32 or, with `wide`, 64 bits; the immediate fits 32 signed bits).
static inline void tape_x_alu_ri(TapeCC* cc, uint32_t alu, uint32_t reg, int32_t value, bool wide)
{
    const bool small = value == (int32_t)(int8_t)value;
    tape_x_rr(cc, (small ? 0x83u : 0x81u) | (wide ? BUSTER_TAPE_X_W : 0u), alu, reg);
    memcpy(cc->cp, &value, 4);
    cc->cp += small ? 1 : 4;
}

// op m, imm for an operand of `size` bytes.
static inline void tape_x_alu_mi(TapeCC* cc, uint32_t alu, const TapeValue* m, int32_t value, uint32_t size)
{
    const bool small = size == 1u || value == (int32_t)(int8_t)value;
    const uint32_t width = size == 8u ? BUSTER_TAPE_X_W : (size == 2u ? BUSTER_TAPE_X_66 : 0u);
    const uint32_t tail = size == 1u || small ? 1u : (size == 2u ? 2u : 4u);
    tape_x_rm(cc, (size == 1u ? 0x80u : (small ? 0x83u : 0x81u)) | width, alu, m, tail);
    memcpy(cc->cp, &value, 4);
    cc->cp += tail;
}

// mov m, imm for an operand of `size` bytes (the immediate fits 32 signed bits).
static inline void tape_x_mov_mi(TapeCC* cc, const TapeValue* m, int32_t value, uint32_t size)
{
    const uint32_t width = size == 8u ? BUSTER_TAPE_X_W : (size == 2u ? BUSTER_TAPE_X_66 : 0u);
    const uint32_t tail = size == 1u ? 1u : (size == 2u ? 2u : 4u);
    tape_x_rm(cc, (size == 1u ? 0xc6u : 0xc7u) | width, 0, m, tail);
    memcpy(cc->cp, &value, 4);
    cc->cp += tail;
}

// The load of a class from memory into a general register, and its store.
static const uint16_t tape_x_load_ops[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_I8] = 0xbe | BUSTER_TAPE_X_0F,
    [TAPE_CLASS_U8] = 0xb6 | BUSTER_TAPE_X_0F,
    [TAPE_CLASS_BOOL] = 0xb6 | BUSTER_TAPE_X_0F,
    [TAPE_CLASS_I16] = 0xbf | BUSTER_TAPE_X_0F,
    [TAPE_CLASS_U16] = 0xb7 | BUSTER_TAPE_X_0F,
    [TAPE_CLASS_I32] = 0x8b,
    [TAPE_CLASS_U32] = 0x8b,
    [TAPE_CLASS_I64] = 0x8b | BUSTER_TAPE_X_W,
    [TAPE_CLASS_U64] = 0x8b | BUSTER_TAPE_X_W,
    [TAPE_CLASS_PTR] = 0x8b | BUSTER_TAPE_X_W,
    [TAPE_CLASS_F32] = 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F3,
    [TAPE_CLASS_F64] = 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2,
    [TAPE_CLASS_HALF] = 0xb7 | BUSTER_TAPE_X_0F,
};

static const uint16_t tape_x_store_ops[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_I8] = 0x88 | BUSTER_TAPE_X_BYTE,
    [TAPE_CLASS_U8] = 0x88 | BUSTER_TAPE_X_BYTE,
    [TAPE_CLASS_BOOL] = 0x88 | BUSTER_TAPE_X_BYTE,
    [TAPE_CLASS_I16] = 0x89 | BUSTER_TAPE_X_66,
    [TAPE_CLASS_U16] = 0x89 | BUSTER_TAPE_X_66,
    [TAPE_CLASS_I32] = 0x89,
    [TAPE_CLASS_U32] = 0x89,
    [TAPE_CLASS_I64] = 0x89 | BUSTER_TAPE_X_W,
    [TAPE_CLASS_U64] = 0x89 | BUSTER_TAPE_X_W,
    [TAPE_CLASS_PTR] = 0x89 | BUSTER_TAPE_X_W,
    [TAPE_CLASS_F32] = 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F3,
    [TAPE_CLASS_F64] = 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2,
    [TAPE_CLASS_HALF] = 0x89 | BUSTER_TAPE_X_66,
};

// ---------------------------------------------------------------------------------------------------------------------
// Jumps. A forward jump's rel32 field holds the offset of the chain's next one until its target is known.

static inline uint32_t tape_cc_jump(TapeCC* cc, uint32_t chain)
{
    uint8_t* const p = cc->cp;
    const uint64_t word = ((uint64_t)chain << 8) | 0xe9u;
    memcpy(p, &word, 8);
    cc->cp = p + 5;
    return (uint32_t)(p + 1 - cc->text);
}

static inline uint32_t tape_cc_jump_if(TapeCC* cc, uint32_t condition, uint32_t chain)
{
    uint8_t* const p = cc->cp;
    const uint64_t word = ((uint64_t)chain << 16) | ((0x80u | condition) << 8) | 0x0fu;
    memcpy(p, &word, 8);
    cc->cp = p + 6;
    return (uint32_t)(p + 2 - cc->text);
}

static inline void tape_cc_patch_chain(TapeCC* cc, uint32_t chain, uint32_t target)
{
    uint8_t* const text = cc->text;
    uint32_t at = chain;
    while (at != 0)
    {
        uint32_t next;
        memcpy(&next, text + at, 4);
        const int32_t rel = (int32_t)(target - (at + 4u));
        memcpy(text + at, &rel, 4);
        at = next;
    }
}

// Two chains as one: the second's end linked to the first's head.
static inline uint32_t tape_cc_join_chains(TapeCC* cc, uint32_t first, uint32_t second)
{
    uint32_t result = first;
    if (second != 0)
    {
        result = second;
        if (first != 0)
        {
            uint8_t* const text = cc->text;
            uint32_t at = second;
            uint32_t next;
            memcpy(&next, text + at, 4);
            while (next != 0)
            {
                at = next;
                memcpy(&next, text + at, 4);
            }
            memcpy(text + at, &first, 4);
        }
    }
    return result;
}

// A label's address into `reg` (`&&name`, GNU): lea reg, [rip + rel32], the field a link of the label's chain until
// its place is known.
static inline void tape_cc_label_address(TapeCC* cc, uint32_t reg, TapeLabel* label)
{
    uint8_t* const p = cc->cp;
    p[0] = (uint8_t)(0x48u | ((reg & 8u) >> 1));
    p[1] = 0x8d;
    p[2] = (uint8_t)(0x05u | ((reg & 7u) << 3));
    const uint32_t at = (uint32_t)(p + 3 - cc->text);
    if (label->offset != 0)
    {
        const int32_t rel = (int32_t)(label->offset - (at + 4u));
        memcpy(p + 3, &rel, 4);
    }
    else
    {
        memcpy(p + 3, &label->fixups, 4);
        label->fixups = at;
    }
    cc->cp = p + 7;
}

// An indirect jump (`goto *expression`, GNU): jmp reg. Under -fcf-protection=branch (#4251) its targets, the labels
// whose addresses are taken, would each need an endbr64, which the path doesn't place: the unit leaves.
static inline void tape_cc_jump_reg(TapeCC* cc, uint32_t reg)
{
    if (__builtin_expect(cc->cf_branch, 0))
    {
        tape_cc_bail(cc, "an indirect goto under -fcf-protection=branch");
    }
    uint8_t* p = cc->cp;
    if (reg >= 8u)
    {
        *p++ = 0x41;
    }
    p[0] = 0xff;
    p[1] = (uint8_t)(0xe0u | (reg & 7u));
    cc->cp = p + 2;
}

// A jump back to a known place: two bytes where it is near.
static inline void tape_cc_jump_back(TapeCC* cc, uint32_t target)
{
    const int64_t near = (int64_t)target - ((int64_t)tape_cc_here(cc) + 2);
    if (near >= -128)
    {
        cc->cp[0] = 0xeb;
        cc->cp[1] = (uint8_t)near;
        cc->cp += 2;
    }
    else
    {
        const int32_t rel = (int32_t)(near - 3);
        cc->cp[0] = 0xe9;
        memcpy(cc->cp + 1, &rel, 4);
        cc->cp += 5;
    }
}

static inline void tape_cc_jump_back_if(TapeCC* cc, uint32_t condition, uint32_t target)
{
    const int64_t near = (int64_t)target - ((int64_t)tape_cc_here(cc) + 2);
    if (near >= -128)
    {
        cc->cp[0] = (uint8_t)(0x70u | condition);
        cc->cp[1] = (uint8_t)near;
        cc->cp += 2;
    }
    else
    {
        const int32_t rel = (int32_t)(near - 4);
        cc->cp[0] = 0x0f;
        cc->cp[1] = (uint8_t)(0x80u | condition);
        memcpy(cc->cp + 2, &rel, 4);
        cc->cp += 6;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The temporaries' registers.

static inline int32_t tape_cc_temp_slot(TapeCC* cc, uint32_t size, uint32_t align)
{
    const int32_t at = (int32_t)(((uint32_t)cc->temps + size + align - 1u) & ~(align - 1u));
    cc->temps = at;
    if ((uint32_t)at > (uint32_t)cc->frame_max)
    {
        cc->frame_max = at;
    }
    return -at;
}

// A value's general registers marked free (rbp, a local array's base under an index, is no temporary).
static inline void tape_cc_release_registers(TapeCC* cc, const TapeValue* v)
{
    if (((BUSTER_TAPE_KINDS_GP >> v->kind) & 1u) != 0)
    {
        uint32_t freed = 1u << v->reg;
        if (v->index != 0)
        {
            freed |= 1u << (v->index & 15u);
        }
        cc->gp_free |= freed & BUSTER_TAPE_GP_TEMPS;
    }
}

// An indirect value's address in one register: the index folded in.
static void tape_cc_collapse(TapeCC* cc, TapeValue* v)
{
    if (v->index != 0)
    {
        const uint32_t index = v->index & 15u;
        const uint32_t to = v->reg == TAPE_RBP ? index : v->reg;
        tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, to, v, 0);
        if (to != index)
        {
            cc->gp_free |= 1u << index;
        }
        v->reg = (uint8_t)to;
        v->index = 0;
        v->disp = 0;
    }
}

// A 128-bit integer held as its low 64 bits in a register (a 64-bit value converted, which stand for their extension:
// BUSTER_TAPE_VALUE_WIDE_SIGNED) leaves it for 16 bytes of the frame, its high half made, since every reader of a
// 128-bit object in memory reads 16 bytes (#4679). The register is free after.
static __attribute__((noinline, cold)) void tape_cc_spill_wide(TapeCC* cc, TapeValue* v)
{
    const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
    const uint32_t reg = v->reg;
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_RBP, slot);
    if ((v->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) != 0)
    {
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 7, reg);
        tape_x_imm8(cc, 63);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_RBP, slot + 8);
    }
    else
    {
        const TapeValue high = { .type = v->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot + 8 };
        tape_x_mov_mi(cc, &high, 0, 8);
    }
    cc->gp_free |= 1u << reg;
    v->kind = TAPE_VALUE_LOCAL;
    v->reg = TAPE_RBP;
    v->disp = slot;
    v->sym = 0;
    v->index = 0;
    v->flags = 0;
}

// The value at `v` leaves its general register(s) for a frame slot: a REG becomes a LOCAL temporary, an address or
// an indirect object its slot's; a 128-bit integer's register 16 bytes (tape_cc_spill_wide).
static __attribute__((noinline)) void tape_cc_spill_value(TapeCC* cc, TapeValue* v)
{
    if (cc->dead != 0)
    {
        // Code that isn't kept can't move a value the kept code made: its registers are just lent, and
        // tape_cc_dead_leave restores them.
        tape_cc_release_registers(cc, v);
    }
    else if (__builtin_expect(v->kind == TAPE_VALUE_REG && (v->type & BUSTER_TAPE_TYPE_DEPTH) == 0 &&
                                  tape_class_in(cc->type_classes[v->type >> BUSTER_TAPE_TYPE_SHIFT], BUSTER_TAPE_CLASSES_WIDE128),
                              0))
    {
        tape_cc_spill_wide(cc, v);
    }
    else
    {
        if (v->kind == TAPE_VALUE_IND)
        {
            // The address in one register first.
            tape_cc_collapse(cc, v);
        }
        else if (v->kind == TAPE_VALUE_REG_DISP && v->disp != 0)
        {
            // This temporary leaves its register here. Form its address before the store with LEA: a spill may sit
            // between a compare and its branch or SETcc, so adding the displacement in the slot would destroy flags.
            tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, v->reg, v->reg, v->disp);
        }
        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, v->reg, TAPE_RBP, slot);
        cc->gp_free |= 1u << v->reg;
        if (v->kind == TAPE_VALUE_IND)
        {
            v->kind = TAPE_VALUE_IND_SLOT;
            v->sym = (uint32_t)slot;
        }
        else
        {
            v->kind = TAPE_VALUE_LOCAL;
            v->reg = TAPE_RBP;
            v->disp = slot;
            v->sym = 0;
        }
    }
}

static __attribute__((noinline)) void tape_cc_spill_xmm_value(TapeCC* cc, TapeValue* v)
{
    if (cc->dead != 0)
    {
        cc->xmm_free |= 1u << v->reg;
        return;
    }
    const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
    tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, v->reg, TAPE_RBP, slot);
    cc->xmm_free |= 1u << v->reg;
    v->kind = TAPE_VALUE_LOCAL;
    v->reg = TAPE_RBP;
    v->disp = slot;
    v->sym = 0;
}

// The lowest value of the expression that holds a general register leaves it.
static __attribute__((noinline)) void tape_cc_spill_one(TapeCC* cc)
{
    bool found = false;
    for (TapeValue* v = cc->values; v <= cc->vtop && !found; v += 1)
    {
        if (((BUSTER_TAPE_KINDS_GP >> v->kind) & 1u) != 0)
        {
            tape_cc_spill_value(cc, v);
            found = true;
        }
    }
    if (!found)
    {
        tape_cc_bail(cc, "an expression needs more registers than the temporaries");
        cc->gp_free = BUSTER_TAPE_GP_TEMPS;
    }
}

// Every value from `from` to the top leaves the caller-saved registers (before a call).
static void tape_cc_spill_all(TapeCC* cc, TapeValue* from, const TapeValue* to)
{
    for (TapeValue* v = from; v <= to; v += 1)
    {
        if (((BUSTER_TAPE_KINDS_GP >> v->kind) & 1u) != 0)
        {
            tape_cc_spill_value(cc, v);
        }
        else if (v->kind == TAPE_VALUE_XMM)
        {
            tape_cc_spill_xmm_value(cc, v);
        }
    }
}

// A free general register, in an order that leaves the first arguments' registers for last: rax, then r10, r9, r8,
// then rcx, rdx, rsi, rdi. No loop over the order: rax is the mask's lowest bit, r10 to r8 the highest of bits 8 to
// 10, and the rest ascend from bit 1 (with none of the eight free the answer is rax, as the loop's was).
static inline uint32_t tape_cc_gp_alloc(TapeCC* cc)
{
    if (__builtin_expect(cc->gp_free == 0, 0))
    {
        tape_cc_spill_one(cc);
    }
    const uint32_t free_mask = cc->gp_free;
    const uint32_t temps = free_mask & BUSTER_TAPE_GP_TEMPS;
    const uint32_t high = temps & ((1u << TAPE_R8) | (1u << TAPE_R9) | (1u << TAPE_R10));
    const uint32_t lowest = (uint32_t)__builtin_ctz(temps | 0x80000000u);
    uint32_t reg = (temps & 1u) == 0 && high != 0 ? 31u - (uint32_t)__builtin_clz(high | 1u) : lowest;
    reg = temps == 0 ? (uint32_t)TAPE_RAX : reg;
    cc->gp_free = free_mask & ~(1u << reg);
    return reg;
}

static inline uint32_t tape_cc_xmm_alloc(TapeCC* cc)
{
    if (__builtin_expect(cc->xmm_free == 0, 0))
    {
        bool found = false;
        for (TapeValue* v = cc->values; v <= cc->vtop && !found; v += 1)
        {
            if (v->kind == TAPE_VALUE_XMM)
            {
                tape_cc_spill_xmm_value(cc, v);
                found = true;
            }
        }
        if (!found)
        {
            tape_cc_bail(cc, "an expression needs more vector registers than there are");
            cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
        }
    }
    // The high registers first: the low ones are the arguments'.
    const uint32_t reg = 31u - (uint32_t)__builtin_clz(cc->xmm_free);
    cc->xmm_free &= ~(1u << reg);
    return reg;
}

// A value's registers are free again (tape_cc_discard writes these tests out: a kind that comes to hold a register is
// added there too).
static inline void tape_cc_release(TapeCC* cc, const TapeValue* v)
{
    const uint32_t kind = v->kind;
    if (((BUSTER_TAPE_KINDS_GP >> kind) & 1u) != 0)
    {
        // rbp, a local array's base under an index, is no temporary: the mask keeps it out.
        uint32_t freed = 1u << v->reg;
        if (v->index != 0)
        {
            freed |= 1u << (v->index & 15u);
        }
        cc->gp_free |= freed & BUSTER_TAPE_GP_TEMPS;
    }
    else if (kind == TAPE_VALUE_XMM)
    {
        cc->xmm_free |= 1u << v->reg;
    }
}

// The general register `reg` is wanted for itself (a shift's count, a division's halves, an argument): whatever
// value of the expression holds it moves to another register or to a slot.
static __attribute__((noinline)) void tape_cc_gp_evict(TapeCC* cc, uint32_t reg)
{
    if (cc->dead != 0)
    {
        cc->gp_free |= 1u << reg;
    }
    else if (((cc->gp_free >> reg) & 1u) == 0)
    {
        for (TapeValue* v = cc->values; v <= cc->vtop; v += 1)
        {
            if (((BUSTER_TAPE_KINDS_GP >> v->kind) & 1u) != 0)
            {
                if (v->reg == reg)
                {
                    if ((cc->gp_free & ~(1u << reg)) != 0)
                    {
                        const uint32_t to = tape_cc_gp_alloc(cc);
                        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, to, reg);
                        v->reg = (uint8_t)to;
                        cc->gp_free |= 1u << reg;
                    }
                    else
                    {
                        tape_cc_spill_value(cc, v);
                    }
                }
                else if (v->kind == TAPE_VALUE_IND && v->index != 0 && (v->index & 15u) == reg)
                {
                    tape_cc_spill_value(cc, v);
                }
            }
        }
    }
}

// `reg` taken for a value: the caller has evicted it or knows it free.
static inline void tape_cc_gp_take(TapeCC* cc, uint32_t reg)
{
    cc->gp_free &= ~(1u << reg);
}

#endif
