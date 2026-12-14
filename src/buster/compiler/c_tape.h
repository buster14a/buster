// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path (#3743): a plain -c of a single C file (#3820), built for throughput. The front streams small windows of
// final tokens (AVX-512 lexing, interned identifiers, directives and macros done) that stay in the core's own caches,
// and the generator turns each window into x86-64 code as it arrives. A unit it doesn't compile leaves, with nothing
// written, for the full pipeline, which prints what the unit needs. The path's plain unit prints nothing itself (#3817);
// its reporting variant (c_tape_try_compile_r, #4403) says the warnings it knows through CTapeRequest.say.

#ifndef BUSTER_C_TAPE_H
#define BUSTER_C_TAPE_H

#include <stdbool.h>
#include <stdint.h>

// What a builtin feature query (__has_attribute, __is_target_os, ...) in an #if asks (#3577): the driver answers it from
// the full pipeline's tables (pp_feature), so that both take every #if alike.
typedef enum CTapeQuery
{
    C_TAPE_QUERY_HAS_ATTRIBUTE,
    C_TAPE_QUERY_HAS_BUILTIN,
    C_TAPE_QUERY_HAS_FEATURE,
    C_TAPE_QUERY_HAS_EXTENSION,
    C_TAPE_QUERY_HAS_C_ATTRIBUTE,
    C_TAPE_QUERY_HAS_DECLSPEC_ATTRIBUTE,
    C_TAPE_QUERY_HAS_CONSTEXPR_BUILTIN,
    C_TAPE_QUERY_IS_TARGET_ARCH,
    C_TAPE_QUERY_IS_TARGET_VENDOR,
    C_TAPE_QUERY_IS_TARGET_OS,
    C_TAPE_QUERY_IS_TARGET_ENVIRONMENT,
    C_TAPE_QUERY_IS_TARGET_VARIANT_OS,
    C_TAPE_QUERY_IS_TARGET_VARIANT_ENVIRONMENT,
    C_TAPE_QUERY_BUILDING_MODULE,
    // Not a query of #if's: whether a function of that name, with external linkage, is one of the library's builtins
    // that are const or pure (abs, isalpha, ...), whose discarded call the full pipeline warns of.
    C_TAPE_QUERY_PURE_LIBRARY_FUNCTION,
    // The same, with its marks (#3820): BUSTER_C_TAPE_LIBRARY_PURE where the builtin is const or pure, and
    // BUSTER_C_TAPE_LIBRARY_NORETURN where it doesn't return (abort, exit), whose call ends what follows it; 0 for a
    // name that isn't a library builtin of the unit, BUSTER_C_TAPE_LIBRARY_BUILTIN in the answer for one that is.
    C_TAPE_QUERY_LIBRARY_FUNCTION_MARKS,
    // The same marks of a name spelled `__builtin_X`, as clang keeps an explicit builtin under -fno-builtin and
    // -fno-builtin-X (#4251): the plain name's marks with its language modes, without the no-builtin options.
    C_TAPE_QUERY_LIBRARY_FUNCTION_MARKS_EXPLICIT,
    // The features (#3820) of a function whose target attribute's string is `name` (NULL: of one
    // without, the unit's), as code generation's check of target features reads them (check_target_feature_text_map):
    // BUSTER_C_TAPE_FEATURE_*.
    C_TAPE_QUERY_TARGET_FEATURES,
    // Not a query of #if's either (#4333): whether `name`, "-W" and a group's name, is a warning group the full pipeline
    // knows, as __has_warning answers it; a #pragma clang diagnostic of one it doesn't is -Wunknown-warning-option's.
    C_TAPE_QUERY_HAS_WARNING,
} CTapeQuery;

// C_TAPE_QUERY_TARGET_FEATURES' answer: of a function's feature map, the features the path's code and builtins need (an instruction of VEX's encoding AVX and AVX2, of EVEX's AVX512F, BW, DQ and VL; a builtin its own), whether
// every feature of the map is the unit's and every one of the unit's the map's, and whether clang takes the string as
// the function's features at all (not "default", and not one it ignores with a warning).
#define BUSTER_C_TAPE_FEATURE_SSE2 0x0001u
#define BUSTER_C_TAPE_FEATURE_SSSE3 0x0002u
#define BUSTER_C_TAPE_FEATURE_AVX 0x0004u
#define BUSTER_C_TAPE_FEATURE_AVX2 0x0008u
#define BUSTER_C_TAPE_FEATURE_AVX512F 0x0010u
#define BUSTER_C_TAPE_FEATURE_AVX512BW 0x0020u
#define BUSTER_C_TAPE_FEATURE_AVX512DQ 0x0040u
#define BUSTER_C_TAPE_FEATURE_AVX512VL 0x0080u
#define BUSTER_C_TAPE_FEATURE_AVX512VBMI 0x0100u
#define BUSTER_C_TAPE_FEATURE_BMI2 0x0200u
#define BUSTER_C_TAPE_FEATURE_SHA 0x0400u
#define BUSTER_C_TAPE_FEATURE_XSAVE 0x0800u
#define BUSTER_C_TAPE_FEATURE_WITHIN_UNIT 0x1000u
#define BUSTER_C_TAPE_FEATURE_HOLDS_UNIT 0x2000u
#define BUSTER_C_TAPE_FEATURE_READ 0x4000u
// FMA: a function's feature as the others are (#4252), and in the unit's answer (#4451) with its contraction being
// clang's `on` (-ffp-contract, the floating point model), which a pragma may change in a scope: where both hold, clang
// fuses a product and a sum.
#define BUSTER_C_TAPE_FEATURE_FMA 0x8000u
#define BUSTER_C_TAPE_FEATURE_CONTRACT 0x10000u
// The 16-bit floating formats' (#4252, c_tape_atomic.c): F16C's conversions of a _Float16 without AVX512-FP16's own
// arithmetic, and AVX512-BF16's (or AVX-NE-CONVERT's) conversion to a __bf16, each of which picks clang's code for them.
#define BUSTER_C_TAPE_FEATURE_F16C 0x20000u
#define BUSTER_C_TAPE_FEATURE_AVX512BF16 0x40000u
#define BUSTER_C_TAPE_FEATURE_AVX512FP16 0x80000u
#define BUSTER_C_TAPE_FEATURE_AVXNECONVERT 0x100000u
// MWAITX (#4252): __builtin_ia32_monitorx's and __builtin_ia32_mwaitx's, which lane.c's wait calls where the target has
// it (__MWAITX__, AMD's). A function with a target attribute keeps only the first 16 bits (BUSTER_TAPE_TARGET_FEATURES):
// its builtin asks the driver again by the attribute's string (tape_cc_function_has).
#define BUSTER_C_TAPE_FEATURE_MWAITX 0x200000u
#define BUSTER_C_TAPE_FEATURES (0x0fffu | BUSTER_C_TAPE_FEATURE_FMA | BUSTER_C_TAPE_FEATURE_F16C | BUSTER_C_TAPE_FEATURE_AVX512BF16 | BUSTER_C_TAPE_FEATURE_MWAITX)
// x87 (#4744): in the unit's answer only, where the path leaves a long double unit to the full pipeline and a
// double-register function where SSE2 is disabled but x87 is not.
#define BUSTER_C_TAPE_FEATURE_X87 0x400000u

// The counts CTapeRequest.out_pipe_windows receives (c_tape_pipe.c's ways).
#define BUSTER_C_TAPE_PIPE_COUNTS 5u

#define BUSTER_C_TAPE_LIBRARY_PURE 1u
#define BUSTER_C_TAPE_LIBRARY_NORETURN 2u
// A printf or scanf of the library, its format checked (#3820): its kind (BUSTER_TAPE_FORMAT_*, c_tape_expr.c) from bit
// 4, its format's argument index from bit 8.
#define BUSTER_C_TAPE_LIBRARY_FORMAT 4u
// Set in every answer of a name that is one of the unit's library builtins (pp_library_builtin: not under -fno-builtin,
// nor of a name -fno-builtin-NAME names, #4251), with or without the marks above.
#define BUSTER_C_TAPE_LIBRARY_BUILTIN 8u

// A file the unit read, for -MD and its kin (#3592): its path as the include search spelled it, whether the rule lists
// it (the main file's record is read but not listed, as the full pipeline's pp_dependencies has it) and whether every
// reading of it was a system header's.
// -H's (#4251): a file an #include entered from the main file, its path as it was opened, and its depth (1: the main
// file's own includes).
typedef struct CTapeShown CTapeShown;
struct CTapeShown
{
    const char* path;
    uint32_t length;
    uint32_t depth;
};

typedef struct CTapeDependency CTapeDependency;
struct CTapeDependency
{
    const char* path;
    uint32_t length;
    bool used;
    bool system;
};

// An x86 builtin the path compiles by the full pipeline's rows (#4252): the rules of c_builtin_x86_rows.inc and the
// instruction records check_x86_lower_row_of makes of them, which the driver keeps (the path's units hold neither the
// rules nor the encoder) and hands over in three answers, each of CTapeRequest.feature_context.
//
// CTapeRequest.x86_builtin: the builtin of a name, where clang has one and a rule lowers it: its type descriptor as
// clang's Builtins tables spell it (the result first, then each parameter), whether it is const or pure, and the
// driver's own handles of it.
#define BUSTER_C_TAPE_X86_ARGUMENTS 8u
#define BUSTER_C_TAPE_X86_OPERANDS 8u
#define BUSTER_C_TAPE_X86_VECTORS 16u
#define BUSTER_C_TAPE_X86_SCRATCH 4u
#define BUSTER_C_TAPE_X86_CODE 128u   // the bytes a row's records encode to, at most (8 records of 15 bytes)
typedef struct CTapeX86Builtin CTapeX86Builtin;
struct CTapeX86Builtin
{
    const char* descriptor;
    uint32_t descriptor_length;
    uint32_t rule;             // the driver's: its rule's index
    const void* info;          // the driver's: clang's record of the builtin
    bool pure;
};

// CTapeRequest.x86_row: a call's row, in a function whose target attribute's string is `target` (NULL: without one).
// `constants` holds the value of each of the call's `argc` arguments that is an integer constant, converted to its
// parameter's type, and `constant_bits` a bit for each such argument. The answer is NULL and the row, or why the call
// has none (a static string): an immediate that isn't a constant, features the function lacks (clang's error), a row
// the function's target can't run.
//   - `immediates`: a bit for each argument the records take as an immediate; the others are the row's operands, in order.
//   - `operand_bytes[j]`: operand j's bytes where it is a vector, which the records read in the vector register
//     `vectors[j]` (CTapeX86Registers), zero past the operand's bytes; 0 for an integer (a pointer among them), which
//     they read in the general register `operands[j]`, extended to 32 bits where it is narrower, and for a float or a
//     double (its bit in `operand_floating`), in the XMM register `operands[j]`.
//   - `vectors`: how many vector registers the records name, `vectors[0]` to `vectors[vectors - 1]`, the operands'
//     among them; `scratch`: how many general scratch registers.
//   - the result: C_TAPE_X86_RESULT_VECTOR, `result_bytes` of it in `vectors[0]`; _INTEGER, an integer of
//     `result_bytes` bytes, signed with `result_signed`, in `integer_result` (the register's bytes past the integer's
//     are unspecified); _FLOAT or _DOUBLE, in `floating_result`; with `zero_test`, the call's value is whether the
//     integer result is 0, an int.
//   - the records write `operands`, `scratch`, the vector registers, k1 to k7 and the flags, and nothing else.
// An integer result's register is the first integer operand's where the row has one (as Tier 0 places them), and a
// floating result's the first floating operand's.
typedef enum CTapeX86Result
{
    C_TAPE_X86_RESULT_VOID,
    C_TAPE_X86_RESULT_VECTOR,
    C_TAPE_X86_RESULT_INTEGER,
    C_TAPE_X86_RESULT_FLOAT,
    C_TAPE_X86_RESULT_DOUBLE
} CTapeX86Result;

typedef struct CTapeX86Row CTapeX86Row;
struct CTapeX86Row
{
    uint32_t records[40];      // the driver's: the row itself
    uint8_t operand_count;
    uint8_t operand_bytes[BUSTER_C_TAPE_X86_OPERANDS];
    uint8_t operand_floating;  // a bit for each operand that is a float or a double
    uint8_t immediates;
    uint8_t vectors;
    uint8_t scratch;
    uint8_t result;            // CTapeX86Result
    uint8_t result_bytes;
    bool result_signed;
    bool zero_test;
};

// CTapeRequest.x86_code: the row's machine code with its registers placed, into `code` (BUSTER_C_TAPE_X86_CODE bytes):
// the count of bytes, or -1 for a row the encoder refuses. Vector registers are 0 to 15.
// A vector operation the driver has a row for (CTapeRequest.x86_vector): one of C's operators on two vectors of
// `bytes` bytes of an element (its bytes, whether it is floating, whether it is signed), a scalar's splat into such a
// vector, its operand the scalar at the element's type (an integer's widened to 32 bits by its sign), an elementwise
// builtin (`builtin`, a CBuiltinId: max, min, clzg, popcount) of `arguments` such vectors, __builtin_convertvector of
// such a vector's first `converted_bytes` (all of it, or a shuffle's first elements: check_vector_convert_shape_row's
// operand) to a vector of their count of elements whose element and bytes are the `result_` fields', or an integer
// reduction (`builtin`, __builtin_reduce_add to _xor) of such a vector, whose `row` of check_vector_reduce_shape_rows'
// one or two is asked: the second's operand is the first's vector (#4252).
typedef enum CTapeX86Operation
{
    C_TAPE_X86_NONE,
    C_TAPE_X86_ADD,
    C_TAPE_X86_SUBTRACT,
    C_TAPE_X86_MULTIPLY,
    C_TAPE_X86_DIVIDE,
    C_TAPE_X86_REMAINDER,
    C_TAPE_X86_SHIFT_LEFT,
    C_TAPE_X86_SHIFT_RIGHT,
    C_TAPE_X86_AND,
    C_TAPE_X86_OR,
    C_TAPE_X86_XOR,
    C_TAPE_X86_LESS,
    C_TAPE_X86_LESS_EQUAL,
    C_TAPE_X86_GREATER,
    C_TAPE_X86_GREATER_EQUAL,
    C_TAPE_X86_EQUAL,
    C_TAPE_X86_NOT_EQUAL,
    C_TAPE_X86_SPLAT,
    C_TAPE_X86_ELEMENTWISE,
    C_TAPE_X86_CONVERT,
    C_TAPE_X86_REDUCE,
    C_TAPE_X86_OPERATION_COUNT
} CTapeX86Operation;

typedef struct CTapeX86Vector CTapeX86Vector;
struct CTapeX86Vector
{
    uint8_t operation;         // CTapeX86Operation
    uint8_t element_bytes;
    uint8_t bytes;
    bool floating;
    bool is_signed;
    uint8_t result_element_bytes; // a conversion's result and the bytes it converts (C_TAPE_X86_CONVERT); 0 for the
    uint8_t result_bytes;         // other operations
    bool result_floating;
    bool result_signed;
    uint8_t converted_bytes;
    uint16_t builtin;          // an elementwise builtin's (C_TAPE_X86_ELEMENTWISE), and its count of operands, or a
    uint8_t arguments;         // reduction's (C_TAPE_X86_REDUCE)
    uint8_t row;               // the reduction's row asked, 0 or 1
};

typedef struct CTapeX86Registers CTapeX86Registers;
struct CTapeX86Registers
{
    uint8_t vectors[BUSTER_C_TAPE_X86_VECTORS];
    uint8_t operands[BUSTER_C_TAPE_X86_OPERANDS];
    uint8_t scratch[BUSTER_C_TAPE_X86_SCRATCH];
    uint8_t integer_result;
    uint8_t floating_result;
};

// A piece of the object's file for CTapeRequest.object_sink: `size` bytes at `bytes` (an iovec's layout).
typedef struct CTapePiece CTapePiece;
struct CTapePiece
{
    const void* bytes;
    uint64_t size;
};

// The warnings the -Wall variant (c_tape_w.c, #4250) leaves a unit for, a bit each (CTapeRequest.wall_families): -Wall's
// and -Wextra's families the full pipeline gives.
#define BUSTER_C_TAPE_WALL_UNUSED_VARIABLE 0x00001u
#define BUSTER_C_TAPE_WALL_UNUSED_BUT_SET_VARIABLE 0x00002u
#define BUSTER_C_TAPE_WALL_UNUSED_LOCAL_TYPEDEF 0x00004u
#define BUSTER_C_TAPE_WALL_UNUSED_FUNCTION 0x00008u
#define BUSTER_C_TAPE_WALL_UNUSED_CONST_VARIABLE 0x00010u
#define BUSTER_C_TAPE_WALL_UNINITIALIZED 0x00020u
#define BUSTER_C_TAPE_WALL_UNUSED_LABEL 0x00040u
#define BUSTER_C_TAPE_WALL_FOR_LOOP_ANALYSIS 0x00080u
#define BUSTER_C_TAPE_WALL_LOGICAL_OP_PARENTHESES 0x00100u
#define BUSTER_C_TAPE_WALL_CHAR_SUBSCRIPTS 0x00200u
#define BUSTER_C_TAPE_WALL_INT_IN_BOOL_CONTEXT 0x00400u
#define BUSTER_C_TAPE_WALL_SELF_ASSIGN 0x00800u
#define BUSTER_C_TAPE_WALL_TAUTOLOGICAL_NEGATION 0x01000u
#define BUSTER_C_TAPE_WALL_TAUTOLOGICAL_OVERLAP 0x02000u
#define BUSTER_C_TAPE_WALL_TAUTOLOGICAL_BITWISE 0x04000u
#define BUSTER_C_TAPE_WALL_UNKNOWN_PRAGMAS 0x08000u
#define BUSTER_C_TAPE_WALL_UNUSED_PARAMETER 0x10000u
#define BUSTER_C_TAPE_WALL_UNUSED_BUT_SET_PARAMETER 0x20000u
#define BUSTER_C_TAPE_WALL_SIGN_COMPARE 0x40000u
// -Wpedantic's, -pedantic's and -pedantic-errors' (#4648), one bit for those the path could meet: a directive between a
// macro's arguments (-Wembedded-directive), GNU's \e, a cast of a record to its own type, a zero-length array, an empty
// record and GNU folding of a constant (an empty unit has a bit of its own, below).
#define BUSTER_C_TAPE_WALL_PEDANTIC 0x80000u
// -Wformat=2's and -Wformat-nonliteral's (#4648): a format that isn't a string literal, and a function that may want a
// format attribute (-Wmissing-format-attribute), both of which a call whose format isn't a literal covers.
#define BUSTER_C_TAPE_WALL_FORMAT_NONLITERAL 0x100000u
// -Wempty-translation-unit's (#4648, -Wpedantic's): a unit without a token, which the -Wall variant that reports says.
#define BUSTER_C_TAPE_WALL_EMPTY_UNIT 0x200000u
// -Wcomment's #4791 extension warning in c89 and C94: a file with a `//` comment, which the full pipeline warns of.
#define BUSTER_C_TAPE_WALL_LINE_COMMENT 0x400000u
// A GNU range designator (#4648): -Wgnu, -Wgnu-designator and -pedantic turn it on (not -Wpedantic, under which
// the full pipeline is silent there).
#define BUSTER_C_TAPE_WALL_GNU_RANGE 0x800000u

// The warnings, on by default, the plain unit leaves a unit for which the command can't print (#4733,
// CTapeRequest.quiet_families), a bit each: -w, -Wno-everything or a -Wno-NAME turns them off, and the unit stays where
// one would be its only diagnostic. Each is a warning, never an error by default; a leave whose reason may be either
// keeps leaving.
#define BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION 0x1u
#define BUSTER_C_TAPE_QUIET_LITERAL_CONVERSION 0x2u
#define BUSTER_C_TAPE_QUIET_BITFIELD_CONSTANT_CONVERSION 0x4u
#define BUSTER_C_TAPE_QUIET_IMPLICIT_CONST_INT_FLOAT_CONVERSION 0x8u
#define BUSTER_C_TAPE_QUIET_POINTER_BOOL_CONVERSION 0x10u
#define BUSTER_C_TAPE_QUIET_C23_EXTENSIONS 0x20u
#define BUSTER_C_TAPE_QUIET_FORMAT 0x40u
#define BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_OUT_OF_RANGE_COMPARE 0x80u
#define BUSTER_C_TAPE_QUIET_NONNULL 0x100u
#define BUSTER_C_TAPE_QUIET_SIZEOF_POINTER_MEMACCESS 0x200u
#define BUSTER_C_TAPE_QUIET_SIZEOF_ARRAY_ARGUMENT 0x400u
#define BUSTER_C_TAPE_QUIET_CONSTANT_LOGICAL_OPERAND 0x800u
#define BUSTER_C_TAPE_QUIET_DISCARDED_QUALIFIERS 0x1000u
#define BUSTER_C_TAPE_QUIET_DIVISION_BY_ZERO 0x2000u
#define BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_POINTER_COMPARE 0x4000u
#define BUSTER_C_TAPE_QUIET_INT_IN_BOOL_CONTEXT 0x8000u
#define BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_CONSTANT_COMPARE 0x10000u
#define BUSTER_C_TAPE_QUIET_DEPRECATED_DECLARATIONS 0x20000u
#define BUSTER_C_TAPE_QUIET_EXPANSION_TO_DEFINED 0x40000u
#define BUSTER_C_TAPE_QUIET_IGNORED_QUALIFIERS 0x80000u
#define BUSTER_C_TAPE_QUIET_IGNORED_ATTRIBUTES 0x100000u
#define BUSTER_C_TAPE_QUIET_VARIADIC_MACROS 0x200000u
#define BUSTER_C_TAPE_QUIET_UNDEF_TRUE 0x400000u
#define BUSTER_C_TAPE_QUIET_INVALID_PP_TOKEN 0x800000u
// A switch on a constant condition no case matches, without a default (#4744): on by default, in no group, so
// only -w, -Wno-everything or a pragma of -Weverything turns it off in the full pipeline's verdict.
#define BUSTER_C_TAPE_QUIET_NO_CASE_MATCHING_SWITCH 0x1000000u
#define BUSTER_C_TAPE_QUIET_VARARGS 0x2000000u

// An asm template assembled (#4247, CTapeRequest.assemble): its code's bytes, written to `bytes` (room for
// `capacity`), its other sections' bytes in `sections`, and the fixups between them. A fixup's field is at
// `offset` in its atom's bytes (the code's, or its section's); a section fixup reaches the target section's
// symbol plus `addend` plus the target atom's place in that section (the assembler leaves the target symbol's
// offset in its atom in `addend`, and the caller adds the atom's place), with the ELF relocation type in `type`.
// A goto fixup in the code is a 32-bit PC-relative field to label plus `addend`; in a section it is a
// relocation against .text whose addend the caller's label places complete at the function's end. The other
// fixups are 32-bit PC-relative fields in the code, the field's value the target's address plus the addend less
// the field's: by `kind`, the statement's asm goto label of that number, or the symbol its operand of that
// number names (#4252), by a PC-relative reference or a call's (the relocation an object gives it:
// R_X86_64_PC32 or R_X86_64_PLT32); or a name the template spells and doesn't define (#4252:
// x86_semantics_test.c's `[rip + x86_semantics_test_state]`), `name_length` bytes at `label` in
// CTapeAsmCode.names.
typedef struct CTapeAsmFixup CTapeAsmFixup;
struct CTapeAsmFixup
{
    uint32_t offset;
    uint32_t label;            // a goto's label, a section's index in `sections`, or BUSTER_C_TAPE_ASM_TEXT_SECTION
    int32_t addend;
    uint32_t kind;
    uint32_t type;             // a section fixup's ELF relocation type (R_X86_64_*)
    uint32_t name_length;
};

#define BUSTER_C_TAPE_ASM_FIXUP_LABEL 0u
#define BUSTER_C_TAPE_ASM_FIXUP_SYMBOL 1u
#define BUSTER_C_TAPE_ASM_FIXUP_SYMBOL_CALL 2u
#define BUSTER_C_TAPE_ASM_FIXUP_NAME 3u
#define BUSTER_C_TAPE_ASM_FIXUP_NAME_CALL 4u
#define BUSTER_C_TAPE_ASM_FIXUP_SECTION 5u
// The asm goto label kind by the name the section-aware path gives it (#4247).
#define BUSTER_C_TAPE_ASM_FIXUP_GOTO BUSTER_C_TAPE_ASM_FIXUP_LABEL
#define BUSTER_C_TAPE_ASM_SECTIONS 8u
#define BUSTER_C_TAPE_ASM_SECTION_BYTES 1024u
#define BUSTER_C_TAPE_ASM_SECTION_FIXUPS 16u
// A fixup target that is the code's own bytes, past the last section index.
#define BUSTER_C_TAPE_ASM_TEXT_SECTION BUSTER_C_TAPE_ASM_SECTIONS

// One other section a template moves to, assembled (#4247): the assembler's descriptor (name, type, flags, link
// class), its bytes, and the fixups its data holds.
typedef struct CTapeAsmSection CTapeAsmSection;
struct CTapeAsmSection
{
    char name[96];
    uint32_t name_length;
    uint32_t type;             // SHT_PROGBITS or SHT_NOBITS
    uint64_t flags;            // SHF_ALLOC, SHF_WRITE or SHF_EXECINSTR
    uint32_t link_class;       // a BUSTER_LINK_CLASS_*
    uint32_t alignment;
    uint32_t size;
    uint8_t bytes[BUSTER_C_TAPE_ASM_SECTION_BYTES];
    CTapeAsmFixup fixups[BUSTER_C_TAPE_ASM_SECTION_FIXUPS];
    uint32_t fixup_count;
};

// A label a template defines that the object names (#4252: x86_semantics_test.c's `x86_semantics_test_return:`, which
// another statement's template reads), local: at `offset` in the code's bytes, its name `name_length` bytes at `name` in
// CTapeAsmCode.names.
typedef struct CTapeAsmLabel CTapeAsmLabel;
struct CTapeAsmLabel
{
    uint32_t offset;
    uint32_t name;
    uint32_t name_length;
};

// The name a template's operand substitution gives a reference to its asm goto label N: the prefix, then N.
#define BUSTER_C_TAPE_ASM_GOTO_PREFIX "buster_tape_goto_"
// The name it gives the symbol its operand N names (an "i" operand's address of a function or an object, #4252): the
// prefix, then N.
#define BUSTER_C_TAPE_ASM_SYMBOL_PREFIX "buster_tape_symbol_"

// `offset` is where the code goes in .text, which a template's alignment directives are laid out against; `alignment`
// receives the alignment the code then needs of .text (1 where it has no such directive). `file_scope` asks for a
// file-scope asm's template: no asm goto labels, the code going into .text where the statement stands.
typedef struct CTapeAsmCode CTapeAsmCode;
struct CTapeAsmCode
{
    uint64_t offset;
    uint32_t alignment;
    uint8_t* bytes;
    uint32_t capacity;
    uint32_t size;
    CTapeAsmFixup* fixups;
    uint32_t fixup_capacity;
    uint32_t fixup_count;
    CTapeAsmSection sections[BUSTER_C_TAPE_ASM_SECTIONS];
    uint32_t section_count;
    bool file_scope;
    // The names of its fixups' names and of its labels (room for `names_capacity` bytes), and its labels; NULL where
    // the caller takes neither (the template's names then refuse).
    uint8_t* names;
    uint32_t names_capacity;
    uint32_t names_used;
    CTapeAsmLabel* labels;
    uint32_t label_capacity;
    uint32_t label_count;
};

// A per-lane reusable cache across multi-file compiles (--lanes): persistent arena spans, predefines index, header
// file bytes/resolutions, and sound leading-#include preamble snapshots. Opaque to callers; one per lane (never shared
// across threads concurrently).
typedef struct CTapeLaneCache CTapeLaneCache;
CTapeLaneCache* c_tape_lane_cache_create(void);
void c_tape_lane_cache_destroy(CTapeLaneCache* cache);

typedef struct CTapeRequest CTapeRequest;
struct CTapeRequest
{
    const char* input_path;
    const char* output_path;         // NULL -> default <basename>.o in current directory; "-" standard output (#4251)
    // Standard input's text (#4251), read by the driver, in place of input_path's file, which then only names the
    // default output ("-": -.o); the unit's main file is "<stdin>" (__FILE__, __BASE_FILE__, its debug information) and
    // no dependency rule lists it. NULL: input_path's file.
    const char* input_text;
    uint32_t input_length;
    const char* predefines_text;     // built-in predefines buffer (when predefines_path == NULL)
    uint32_t predefines_length;
    uint32_t flt_eval_method;        // the builtin __FLT_EVAL_METHOD__'s value, with either predefines (#3577)
    const char* predefines_path;     // optional --predefines FILE path
    const char* const* directories;
    const uint8_t* directory_system;
    uint32_t directory_count;
    uint32_t angled_first;
    const char* const* macros;       // "Dname", "Dname=val", or "Uname"
    uint32_t macro_count;
    const char* const* includes;     // -include files
    uint32_t include_count;
    bool pic;
    bool exceptions;                 // -fexceptions: a cleanup variable leaves, its landing pad unmade (#4701)
    bool library;                    // -fPIC or -fpic (pic without PIE's): thread-locals by general-dynamic (#4702)
    bool popcnt;                     // the selected output target permits POPCNT
    bool no_x87;                     // -mno-80387 (#4744): a long double definition slot or object use leaves
    bool no_sse2;                    // -mno-sse2 (#4744): a double register return leaves
    bool unwind_tables;
    bool unsigned_char;
    bool common;                     // -fcommon (#4251): a tentative definition of external linkage nothing initializes,
                                     // not weak, thread-local or in a named section, is a common symbol (SHN_COMMON)
    bool function_sections;          // -ffunction-sections (#4251): each function's code in its own .text.<name> section
    bool data_sections;              // -fdata-sections (#4251): each named object's bytes in its own
                                     // .data.<name>/.bss.<name>/.rodata.<name> section (a named section's object
                                     // keeps the section it names, as clang's does)
    uint8_t default_visibility;      // -fvisibility= (#4251): 0 default, 1 hidden (internal's too), 2 protected, as
                                     // predefines_default_visibility; a definition of external linkage without a
                                     // visibility of its own (an attribute's or a pragma's) takes it
    // -fpatchable-function-entry=N,M[,SECTION] (#4251): N nops at each function's entry, M of them before its symbol, and
    // an entry of the patch area's address for each in SECTION (NULL: __patchable_function_entries). N 0: none.
    uint32_t patchable_count;
    uint32_t patchable_offset;
    const char* patchable_section;
    uint8_t cf_protection;           // -fcf-protection (#4251): predefines_cf_protection's bits, 1 branch's (endbr64 at every
                                     // function's entry, notrack on a switch's table jump), 2 return's; with either, the
                                     // object's .note.gnu.property says them
    uint8_t stack_protector;         // -fstack-protector (#4251): 0 none, 1 -fstack-protector's, 2 -strong's, 3 -all's; a
                                     // function that asks for one keeps the canary below its saves and checks it at each
                                     // return, calling __stack_chk_fail where it changed
    bool stack_clash;                // -fstack-clash-protection (#4251): a frame of a page or more is grown a page at a
                                     // time, each page written
    bool short_enums;                // -fshort-enums (#4251): an enum's underlying type is the smallest integer type
                                     // over its enumerators, as a packed enum's is
    bool short_wchar;                // -fshort-wchar (#4251): wchar_t is unsigned short (the predefines' __WCHAR_TYPE__
                                     // says it to headers' typedefs), its literals' type and width with it
    uint32_t pack_struct;            // -fpack-struct[=N] (#4251): a cap on every record's field alignment (1 for the
                                     // bare option, 0 for none), #pragma pack's initial value: pop and reset
                                     // return to it, as clang's do
    bool c23;
    bool c89;                        // a standard before C99 (#4251): `restrict` is an identifier, and `inline` is one
                                     // without GNU's keywords, whose line comments a unit with `//` leaves for
    bool before_c11;                 // a standard before C11 (#4715): u, U and u8 are no encoding prefixes, as clang has
                                     // them (`u8"a"` is the identifier u8 and a string)
    bool gnu_inline;                 // GNU's inline semantics (-std=gnu89, -fgnu89-inline: predefines_gnu_inline): an
                                     // extern inline definition is the one not emitted, a plain inline one external
    bool strict_iso;                 // -std=cNN without GNU's extensions: `, ## __VA_ARGS__` and main as clang has them there
    bool no_gnu_keywords;            // asm, and typeof before C23, are identifiers (-std=cNN, -fno-gnu-keywords, -fno-asm)
    bool trigraphs;                  // trigraphs are replaced (-std=c99/c11/c17, -trigraphs): a unit that has one leaves
    uint8_t raw_strings;             // raw string literals (#3600): 1 their R and LR forms (GNU's modes from C99, as the full
                                     // pipeline's pp_raw_strings), 2 also u8R, uR and UR (from C11); a unit with one leaves
    bool quiet;                      // -w (suppress warnings)
    bool freestanding;               // -ffreestanding: no hosted main, whose -Wmain the full pipeline then doesn't give (#4383)
    bool release;                    // release arenas before return (false for terminal CLI exit)
    bool avoid_huge_pages;           // busy host (#672/#1561): advise MADV_NOHUGEPAGE to avoid 8-core THP lock contention
    uint8_t huge_way;                // cached THP mode from arena_page_policy (0: probe, 1: ask, 2: plain fresh mmap)
    bool tape_pipe;                  // the front on a thread of its own (c_tape_pipe.c, #3743), where the compile may run on two CPUs
    bool tape_pipe_thread;           // a test's, with tape_pipe: the front's thread started before the unit's first window, so that
                                     // a unit of one window, which starts none otherwise, runs through it too
    void (*mark_stage)(void* context, uint32_t stage_id);
    void* clock_context;
    uint32_t stage_setup;
    uint32_t stage_preprocess;
    uint32_t stage_codegen;
    uint32_t stage_object_write;
    uint32_t* out_token_count;       // optional: receives preprocessed token count for --time-stages
    const char** out_bail_reason;    // optional: on a bailout, receives the rule that refused (a static string, #3577)
    uint32_t* out_pipe_windows;      // optional: where the front ran on a thread of its own, receives the
                                     // BUSTER_C_TAPE_PIPE_COUNTS counts of the windows its generator took and the threads
                                     // it started (c_tape_pipe.c's ways)
    // The full pipeline's answer to a feature query on a name as written (CTapeQuery, #3577); NULL refuses them all.
    uint32_t (*feature_query)(void* context, uint32_t query, const uint8_t* name, uint32_t length);
    void* feature_context;
    // A library function's builtin prototype (#4383), of feature_context: where `name` is a C library function that
    // clang makes a builtin of the unit (its builtin table's row of the name with attribute f, which the unit's language
    // and options enable), that row's type descriptor (`*length` letters, none for a row without a type), with
    // `*unchecked` where the row has attribute T (a declaration whose prototype names a type the unit hasn't declared
    // goes unchecked); NULL for any other name. NULL: no name is one, and the path checks no declaration against one.
    // `explicit_builtin` (#4251): the name is a `__builtin_X`'s X, whose prototype clang keeps under -fno-builtin
    // and -fno-builtin-X, where a plain name's goes; the caller for a declaration passes false.
    const char* (*library_prototype)(void* context, const uint8_t* name, uint32_t length, uint32_t* descriptor_length, bool* unchecked,
                                     bool explicit_builtin);
    // The check of target features (#3820), of feature_context: whether a function whose target
    // attribute's string is `callee` (NULL: one without) holds only features one whose string is `caller` (NULL:
    // likewise) holds, as code generation's check reads them (check_target_feature_text_map). NULL: never.
    bool (*target_covers)(void* context, const uint8_t* caller, uint32_t caller_length, const uint8_t* callee, uint32_t callee_length);
    // The x86 builtins' rows (#4252, CTapeX86Builtin, CTapeX86Row, CTapeX86Registers above), of feature_context. NULL:
    // the path has only the builtins it encodes itself (c_tape_vector.c), and a unit with any other leaves.
    bool (*x86_builtin)(void* context, const uint8_t* name, uint32_t length, CTapeX86Builtin* builtin);
    const char* (*x86_row)(void* context, const CTapeX86Builtin* builtin, const uint8_t* target, uint32_t target_length, const int64_t* constants,
                           uint32_t constant_bits, uint32_t argc, CTapeX86Row* row);
    int32_t (*x86_code)(void* context, const CTapeX86Row* row, const CTapeX86Registers* registers, uint8_t* code);
    const char* (*x86_vector)(void* context, const CTapeX86Vector* operation, const uint8_t* target, uint32_t target_length, CTapeX86Row* row);
    // -MD and its kin (#3592): once the unit has compiled and before its object is written, the files it read, one
    // record a file (by device and inode, under the first path it was read by) in the order of their first reading, as
    // the full pipeline's pp_dependency_observe records them. A false return leaves the unit to the full pipeline.
    // NULL collects nothing.
    bool (*dependencies)(void* context, const CTapeDependency* files, uint32_t count);
    void* dependency_context;
    // -H (#4251): once the unit has compiled and before its object is written, the files its #include lines entered from
    // the main file (not from -include's, nor a file one of those included), in their order: a file a guard or
    // #pragma once kept out is none, as clang's. A false return leaves the unit to the full pipeline. NULL: none kept.
    bool (*shown)(void* context, const CTapeShown* files, uint32_t count);
    void* shown_context;
    // -S (#3817's step 2): where set, the finished object goes here in place of the file output_path names, the ELF
    // file's bytes in `count` pieces (CTapePiece) in file order, `size` in all, for the driver to write as its text
    // (c_tape_assembly.c). It answers as the path does: 0 written, 1 left to the full pipeline (with `*reason`, a static
    // string, why), -1 a file it couldn't write, of which it says nothing (the full pipeline reports its own). NULL
    // writes the object.
    int (*object_sink)(void* context, const CTapePiece* pieces, uint32_t count, uint64_t size, const char** reason);
    void* object_sink_context;
    // An executable's unit (#3817), whose link reads the object in memory: where set, no file is written (output_path
    // is not read), and the object's bytes, the file's, go where this returns for their count, which the caller keeps
    // past the compile; NULL from it fails the compile (-1).
    uint8_t* (*object_memory)(void* context, uint64_t bytes);
    void* object_context;
    // The unit's object goes to a link (#3817), which must end as the full pipeline's object's does. That one refers to
    // a symbol whose address the unit takes and discards (`(void)f;`), and the path's doesn't: a unit whose object
    // would neither define nor refer to such a symbol leaves, as a link of it could pass where today's fails.
    bool linked;
    // Where the unit left for a warning the reporting variant says (#4403), receives true: the driver then tries
    // c_tape_try_compile_r before the full pipeline. Optional; any other bailout leaves it false.
    bool* out_bail_reportable;
    // The reporting variant's (c_tape_try_compile_r): what the unit has to say, clang's text for its warnings with
    // their count after them, once it has compiled and before its object is written. The bytes are the path's until
    // the call returns; a false return leaves the unit to the full pipeline. The plain unit never calls it.
    bool (*say)(void* context, const char* text, uint64_t length);
    void* say_context;
    // Inline assembly (#4247): an asm template, operands substituted where the statement has them (AT&T syntax, as
    // GNU as reads it; a file-scope asm's template verbatim), assembled by buster's assembler into `code`, sections
    // it moves to included. False, with `*reason` (a static string), where the assembler refuses it or what it makes
    // isn't bytes the path places: a section of a kind or flags it doesn't place, data that needs a relocation to a
    // symbol, a label the object would name (anything but a `.L` label or a number), or a reference to any symbol
    // but the statement's asm goto labels (BUSTER_C_TAPE_ASM_GOTO_PREFIX). NULL: a template of any instruction
    // leaves the unit. c_tape_assemble is the compiler's.
    bool (*assemble)(const uint8_t* text, uint64_t length, CTapeAsmCode* code, const char** reason);
    // Optional per-lane persistent cache (c_tape_lane_cache_create): reuses arena pages, predefines, header files,
    // and sound preamble snapshots across multi-file units on the same lane. NULL for single-unit compiles.
    CTapeLaneCache* lane_cache;
    // Optional lazy include-search setup (#4637): when `directories == NULL`, called on first #include so units
    // without includes skip directory probing at startup.
    bool (*prepare_search)(void* context, const char* const** directories, const uint8_t** directory_system, uint32_t* directory_count, uint32_t* angled_first);
    void* search_context;
    // The -Wall variant's (c_tape_w.c, #4250): the families of warnings the command turns on, the full pipeline's own
    // verdict for each (BUSTER_C_TAPE_WALL_*); the variant leaves a unit for those alone. (Last, so that the fields the
    // other units read keep their places.)
    uint32_t wall_families;
    // The plain unit's (#4733): the default warnings the command can't print, the full pipeline's own verdict for each
    // (BUSTER_C_TAPE_QUIET_*); a leave for those alone is no leave.
    uint32_t quiet_families;
    // SOURCE_DATE_EPOCH (#4251): set (nonzero), its seconds, which __DATE__ and __TIME__ spell in UTC as clang's do; the
    // driver checked it as the preprocessor does (check_driver_tape_epoch). Unset, they spell the time of day, local.
    uint8_t source_date_epoch_set;
    int64_t source_date_epoch;
    // Already-preprocessed input (#4251, a `.i` by suffix, never `-x c`'s): no predefines, command-line macros or
    // forced includes reach the front, no builtin macro is registered and no directive but a line marker, `#line`
    // and `#pragma` is taken, as the full pipeline keeps a preprocessed unit's macro names as identifiers. The
    // driver zeroes those fields where it sets this; the front gates them too, for a direct caller.
    bool preprocessed;
};

// CTapeRequest.assemble's function: the template assembled by assembler.c's asm_assemble, on a scratch arena of the
// calling thread's.
bool c_tape_assemble(const uint8_t* text, uint64_t length, CTapeAsmCode* code, const char** reason);

// Returns 0 on success (object written), 1 on a clean bailout (nothing written: the caller runs the full pipeline),
// or -1 where the object couldn't be written (the path prints nothing: the caller's full pipeline compiles the unit
// and reports its own failure to write).
int c_tape_try_compile(const CTapeRequest* request);

// The reporting variant (#4403, #3817's step 4): the path compiled a fourth time (c_tape_r.c), which compiles a unit
// the plain one left for a warning it knows (CTapeRequest.out_bail_reportable), says the warning through
// CTapeRequest.say and writes the object the plain unit writes under -w. What it can't say exactly it leaves (1), as
// the plain unit does. docs/tape-path.md, "What the path says".
int c_tape_try_compile_r(const CTapeRequest* request);

// The tests' entry to that unit: a compile at the windows' sizes given (0: the front's own).
int c_tape_compile_r(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens);

// The -Wall variant (#4250, #4243's list 3): the path compiled a fifth time (c_tape_w.c), for a command whose warning
// options ask for -Wall. It leaves a unit (1) wherever a warning -Wall turns on could be printed, as the plain unit
// does for the default ones, and writes the object the plain unit writes otherwise. docs/tape-path.md, "-Wall".
int c_tape_try_compile_w(const CTapeRequest* request);

// The tests' entry to that unit: a compile at the windows' sizes given (0: the front's own).
int c_tape_compile_w(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens);

// The -Wall variant that reports (#4647): the path compiled a sixth time (c_tape_wr.c), for a unit the -Wall variant left
// for a warning it says (CTapeRequest.out_bail_reportable): an unused parameter (-Wunused-parameter), and the reporting
// variant's. It says them through CTapeRequest.say, in the full pipeline's order, leaves (1) wherever the -Wall variant
// leaves for anything else or it can't say one exactly, and otherwise writes the plain unit's object.
int c_tape_try_compile_wr(const CTapeRequest* request);

// The tests' entry to that unit: a compile at the windows' sizes given (0: the front's own).
int c_tape_compile_wr(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens);

// The same with the unit's debug information (-g): DWARF 5 sections in the object, whose code and data are what
// c_tape_try_compile writes. It is the path compiled a second time (c_tape_g.c), so that a compile without -g runs
// no code of it. docs/tape-path.md, "Debug information".
int c_tape_try_compile_g(const CTapeRequest* request);

// The tests' entry to that unit: a compile at the windows' sizes given (0: the front's own).
int c_tape_compile_g(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens);

// The reporting variant with debug information (#4613): the path compiled a seventh time (c_tape_rg.c, both
// BUSTER_TAPE_REPORT and BUSTER_TAPE_DWARF), for a -g unit the -g unit left for a warning the reporting variant
// says (CTapeRequest.out_bail_reportable). It says the warning through CTapeRequest.say, as c_tape_try_compile_r
// does, and writes the -g unit's object. What it can't say exactly it leaves (1), as the others do.
int c_tape_try_compile_rg(const CTapeRequest* request);

// The tests' entry to that unit: a compile at the windows' sizes given (0: the front's own).
int c_tape_compile_rg(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens);

// The stream variant (#4191, step 3 of #3817): the path compiled a third time (c_tape_stream.c), with its second sink
// compiled in. Where the generator's x86 sink writes an instruction for a reduction, the stream sink writes an entry of
// the typed stream Tier 1 reads (typed_stream.h's Tier0Function): a function's entries in evaluation order, its locals and its
// calls. The unit's object isn't written. What comes back is the hand-over: the unit's functions as columns, in the
// typed stream's own numbering, with the unit's symbols by name. A function the sink doesn't write yet has its reason
// in `refusal` and no columns, and is the lowering's while the lowering exists.
//
// The kinds and classes the sink writes, numbered as the typed stream numbers them (BUSTER_TYPED_*): the tape path's
// unit reads no header of the backend's, and c_tape_stream_test.c, which reads both, asserts each.
#define BUSTER_C_TAPE_TYPED_CONST 1
#define BUSTER_C_TAPE_TYPED_LOCAL 2
#define BUSTER_C_TAPE_TYPED_LOCAL_ADDRESS 3
#define BUSTER_C_TAPE_TYPED_GLOBAL 4
#define BUSTER_C_TAPE_TYPED_GLOBAL_ADDRESS 5
#define BUSTER_C_TAPE_TYPED_DUP 6
#define BUSTER_C_TAPE_TYPED_NEG 7
#define BUSTER_C_TAPE_TYPED_NOT 8
#define BUSTER_C_TAPE_TYPED_CONVERT 9
#define BUSTER_C_TAPE_TYPED_LOAD 10
#define BUSTER_C_TAPE_TYPED_ADD 11
#define BUSTER_C_TAPE_TYPED_SUB 12
#define BUSTER_C_TAPE_TYPED_MUL 13
#define BUSTER_C_TAPE_TYPED_DIV 14
#define BUSTER_C_TAPE_TYPED_MOD 15
#define BUSTER_C_TAPE_TYPED_AND 16
#define BUSTER_C_TAPE_TYPED_OR 17
#define BUSTER_C_TAPE_TYPED_XOR 18
#define BUSTER_C_TAPE_TYPED_SHL 19
#define BUSTER_C_TAPE_TYPED_SHR 20
#define BUSTER_C_TAPE_TYPED_PTR_ADD 21
#define BUSTER_C_TAPE_TYPED_EQ 22
#define BUSTER_C_TAPE_TYPED_NE 23
#define BUSTER_C_TAPE_TYPED_LT 24
#define BUSTER_C_TAPE_TYPED_LE 25
#define BUSTER_C_TAPE_TYPED_GT 26
#define BUSTER_C_TAPE_TYPED_GE 27
#define BUSTER_C_TAPE_TYPED_STORE 28
#define BUSTER_C_TAPE_TYPED_SET 29
#define BUSTER_C_TAPE_TYPED_STORE_LOCAL 30
#define BUSTER_C_TAPE_TYPED_SET_LOCAL 31
#define BUSTER_C_TAPE_TYPED_STORE_GLOBAL 32
#define BUSTER_C_TAPE_TYPED_SET_GLOBAL 33
#define BUSTER_C_TAPE_TYPED_CALL 34
#define BUSTER_C_TAPE_TYPED_DISCARD 35
#define BUSTER_C_TAPE_TYPED_BRANCH_FALSE 36
#define BUSTER_C_TAPE_TYPED_BRANCH_TRUE 37
#define BUSTER_C_TAPE_TYPED_JUMP 38
#define BUSTER_C_TAPE_TYPED_JUMP_VALUE 39
#define BUSTER_C_TAPE_TYPED_RETURN 40
#define BUSTER_C_TAPE_TYPED_CLASS_VOID 0
#define BUSTER_C_TAPE_TYPED_CLASS_I8 1
#define BUSTER_C_TAPE_TYPED_CLASS_U8 2
#define BUSTER_C_TAPE_TYPED_CLASS_I16 3
#define BUSTER_C_TAPE_TYPED_CLASS_U16 4
#define BUSTER_C_TAPE_TYPED_CLASS_I32 5
#define BUSTER_C_TAPE_TYPED_CLASS_U32 6
#define BUSTER_C_TAPE_TYPED_CLASS_I64 7
#define BUSTER_C_TAPE_TYPED_CLASS_U64 8
// A local's flag (CTapeStreamFunction.local_flags): a LOCAL_ADDRESS names it.
#define BUSTER_C_TAPE_TYPED_LOCAL_ADDRESS_TAKEN 0x01
// A symbol's linkage, for the hand-over (CTapeStreamUnit.symbol_flags): what decides how code reaches it.
#define BUSTER_C_TAPE_SYMBOL_DEFINED 0x01u      // the unit defines it (a tentative definition too)
#define BUSTER_C_TAPE_SYMBOL_INTERNAL 0x02u     // internal linkage
#define BUSTER_C_TAPE_SYMBOL_HIDDEN 0x04u
#define BUSTER_C_TAPE_SYMBOL_PROTECTED 0x08u
#define BUSTER_C_TAPE_SYMBOL_WEAK 0x10u
#define BUSTER_C_TAPE_SYMBOL_FUNCTION 0x20u
#define BUSTER_C_TAPE_SYMBOL_THREAD_LOCAL 0x40u

// One function of the unit. The entries: kinds, classes and values, `count` of each. The locals: the parameters first,
// in the signature's order, then the block's objects in their declarations' order; a class and the typed stream's
// flags each. The calls: call c's callee (a unit symbol; 0 is none), its result's class, whether its callee's type is
// variadic, and its arguments' classes, `call_argument_counts[c]` of them from `call_first[c]` in `argument_classes`.
// A scalar signature's ABI rows follow from these classes; the reader makes them.
typedef struct CTapeStreamFunction CTapeStreamFunction;
struct CTapeStreamFunction
{
    // The function's symbol in the unit's, and its name (the symbol's).
    const uint8_t* name;
    uint32_t name_length;
    uint32_t symbol;
    // Null where the columns are the function's; else what the sink doesn't write yet (a static string).
    const char* refusal;
    const uint8_t* kinds;
    const uint8_t* classes;
    const uint64_t* values;
    uint32_t count;
    const uint8_t* local_classes;
    const uint8_t* local_flags;
    uint32_t local_count;
    uint32_t parameter_count;
    uint8_t result_class;
    const uint32_t* call_targets;
    const uint32_t* call_first;
    const uint32_t* call_argument_counts;
    const uint8_t* call_variadic;
    const uint8_t* call_result_classes;
    const uint8_t* argument_classes;
    uint32_t call_count;
    uint32_t argument_count;
};

// A unit's hand-over. Symbol s (0 is no symbol) is named symbol_names[s], symbol_name_lengths[s] bytes and a NUL, and
// has the linkage symbol_flags[s] says (BUSTER_C_TAPE_SYMBOL_*), from which the reader decides how code reaches it
// (Tier0Function.symbol_access), as the emission does for the lowering's. A GLOBAL's, a store's and a call row's
// symbol is one of these. Everything is in the unit's own memory, which c_tape_stream_release frees.
typedef struct CTapeStreamUnit CTapeStreamUnit;
struct CTapeStreamUnit
{
    const CTapeStreamFunction* functions;
    uint32_t function_count;
    const uint8_t* const* symbol_names;
    const uint32_t* symbol_name_lengths;
    const uint8_t* symbol_flags;
    uint32_t symbol_count;
    void* memory;
    uint64_t memory_bytes;
};

// What the hand-over's reader answers while the unit is compiled.
typedef struct CTapeStreamReader CTapeStreamReader;
struct CTapeStreamReader
{
    // Whether the reader gives a direct call of the function named `name` a form of its own, which a CALL entry of its
    // symbol isn't: the lowering computes abs's and memcpy's calls inline, and marks the function that calls setjmp
    // (Tier0Function.calls_returns_twice). The sink refuses a function that calls one. NULL: no name.
    bool (*lowered_call)(void* context, const uint8_t* name, uint32_t length);
    void* context;
};

// Compiles the request's unit by the stream variant into `unit`, for `reader` (NULL: one that answers nothing).
// Returns 0 with the hand-over, or 1 where the unit leaves the tape path (the reason at request->out_bail_reason), with
// nothing to release. No object is written.
int c_tape_stream_compile(const CTapeRequest* request, const CTapeStreamReader* reader, CTapeStreamUnit* unit);
void c_tape_stream_release(CTapeStreamUnit* unit);

// The path's tests (`build/compiler test-tape`).
int run_c_tape_tests(int argc, char** argv);

// The paths' differential (c_paths_differential.c): every C file under the directories ARGV names compiled with -c by
// default and by the full pipeline alone, which must print alike; COMMAND names the command in its report.
// `test-tape --differential` (#3577, #3818).
int c_paths_differential(const char* command, int argc, char** argv);

#endif
