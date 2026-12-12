// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's stream sink (#3817's step 3, #4191): what c_tape_stream.h's hooks write. The generator compiles
// a function as it always does, and at each reduction the sink writes the typed stream's entries for it (typed_stream.h
// says what an entry means; c_tape.h has the numbers this unit writes, which the reader checks against that header's).
//
// How a reduction becomes entries. The generator's value stack holds lazy values (a constant, a local, a global) until
// an operation needs one in a register; the sink keeps a mark for each place of that stack:
//   - LAZY: nothing written yet. The value is the generator's own, read where its entry is written: a constant is a
//     CONST, a local a LOCAL (its binding carries the local's number, tape_stream_local), a global a GLOBAL.
//   - EMITTED: the value's entries are written, from `start`; `cls` is the class its last entry leaves.
//   - PLACE_LOCAL, PLACE_GLOBAL: an assignment's target, which the store's entry names (its number is kept with the
//     mark: the generator may move a target's address to the frame before the store).
//   - CALLEE: a call's function, whose row was numbered where the call opened (the lowering numbers them so).
//   - TRUTH: the result of `!`, `&&` or `||`, not written yet as a value or as a branch (below).
//   - DESIGNATOR: an object of a named global at a constant offset (`g.a`, `arr[2]`, `*&g`), nothing written yet. The
//     lowering folds every step but the last into the symbol's address and writes the last one where the object is
//     read (TapeStreamStep); its address (`&g.a`) is folded whole.
//   - ADDRESS: an address constant used as a value (a global's address and an offset), written as GLOBAL_ADDRESS and a
//     PTR_ADD where it is used.
//   - MEMORY: an object whose address is written (`*p`, `p->a`, `a[i]`): a read of it writes its LOAD.
//   - PLACE_MEMORY: an assignment's target through memory, whose address is written; the STORE comes after the value.
//   - UPDATE: a compound assignment's or a prefix `++`'s target after its old value is read (DUP and LOAD through
//     memory), waiting for the operation and its store.
// Before an operation's own entries, every lazy value under its operands is written, lowest first: the stream is in
// evaluation order, left operand first. A conversion of a value whose entries are no longer the stream's last (the left
// operand of `a + f(b)`, converted once the right one's class is known) is kept in a list and put in its place at the
// function's end; a single CONST is rewritten instead, as the lowering folds a constant's conversion.
//
// Jumps. A jump's value is its target's entry, counted from the function's first. A jump written before its target is
// known is a link of a chain: its value is the chain's previous jump (plus one, 0 at the end), and tape_stream_patch
// gives every link the target once the sink reaches it. A statement keeps its chains with the generator's control
// record (TapeStreamControl): an `if`'s way to its else and past it, a loop's exits and continues, a switch's exits. A
// label's entry, or the chain of the gotos before it, is kept by the generator's label number.
//
// Truths. The lowering writes `!`, `&&` and `||` in two ways, by where the result goes, and the generator reduces an
// operator before that is known. So the sink leaves a TRUTH: the plain value's entries are written, and a run of
// operators (TapeStreamTruth, innermost first) waits with it, each `&&` and `||` with the chain of the branch its first
// operand took. Where the truth is a condition (tape_stream_branch) each level's chain joins the statement's own
// target or goes past the test, a `!` turning the branch around; where it is a value (tape_stream_truth_value) the
// second operand's truth is carried to a join by a JUMP_VALUE and the chain arrives at the constant. A first operand
// that is `!`s of a plain value is one branch, turned; when its level becomes a value after all, the test is put back
// as the lowering writes it there, by rewriting the branch and inserting the comparisons before it.
//
// Joins. `?:` and a logical value end in a join that both ways reach with the value. The lowering sinks a conversion
// of such a value into the ways (tape_stream_convert): a logical value's before its JUMP_VALUE and into its constant,
// a conditional's into both arms where a direct arm is an integer constant. An arm that is itself a join would take
// the conversion further in, which the sink refuses.
//
// Switches. The lowering dispatches a switch by a jump table or by compares (tape_stream_switch_table has its rule);
// the sink writes the second and refuses the first. The value is set in a hidden local (the lowering numbers them
// after the function's declared ones, by their owners' starts, the outer owner first), the body follows, and at the switch's end the compares (each case in the source's order,
// then a JUMP to the default or past the body) are inserted before the body.
//
// Late entries (TapeStreamInsert) are put in at the function's end, in the order of their places, and every jump's
// target moves by the entries put in before it (tape_stream_moved): an insert that is part of what the target starts
// (a switch's compares, a second arm's conversion) is `inside`, one that belongs to the code before it is not.
//
// Places. An array decays where it is used, as in the generator: an array global's name is an address constant until
// it is indexed or read. Pointer `+` and `-` write PTR_ADD with the element's size (a NEG first for `-`), a pointer
// difference SUB.U64, CONVERT.I64 and a shift or a division by the element's size, or nothing for bytes. A compound
// assignment through memory is DUP, LOAD, the operation, STORE; a postfix `++` or `--` through memory keeps the address
// and the old value in two hidden locals (below), as the lowering does. `&local` writes LOCAL_ADDRESS and marks the
// local address-taken.
//
// Commas. A comma's left operand is discarded where the comma arrives; its value is finished where its frame closes or
// at the frame's next comma or `:` (tape_stream_commas). A `&&` or `||` there is carried to its join as a value, and no
// conversion goes into its arms. A constant right operand is the lowering's to fold unless the left one has an effect.
//
// What follows a jump. After a return, a goto, a break or a continue the lowering writes nothing until a label or a
// case (`jumped`). The sink drops a jump statement there, which has no entries of its own to hold back, and refuses
// any other statement, whose reductions the generator still makes.
//
// The sink writes functions of integer and pointer scalars: locals and globals read and assigned, arithmetic,
// comparisons, casts, direct calls, the control flow above, and the places: members, loads and stores through
// pointers, indexing, `&`, compound assignment, `++`, `--` and the comma. Of places it refuses record or array locals
// and parameters, volatile objects, bit-fields, `_Bool` and floating members, record values, strings, thread-locals,
// a function's name as a value, and what the lowering folds and the generator doesn't (address constants compared,
// subtracted, tested or converted to integers). Anything else refuses the function
// (tape_stream_refuse): its columns are dropped, its record says why, and the lowering keeps it. A value the sink has
// no mark for and can't read as a leaf is refused too, so an operation without a hook can't write a wrong stream
// silently. In the generator's dead spans (a sizeof's operand, a case's constant) the hooks do nothing: the generator
// writes no code there and leaves a constant. Three refusals are for
// what the lowering knows and the generator doesn't hand over yet: a function's static object (whose symbol the two
// name differently), a call of a library function the reader gives a form of its own (CTapeStreamReader.lowered_call:
// abs and memcpy computed inline, setjmp's caller marked), and any call once the unit has declared a returns_twice
// function, an attribute the generator ignores (tape_stream_attribute).
//
// The streams are the lowering's entry for entry where it takes the same function (test-tape-stream compares them):
// the same order of locals and call rows, its normal forms for a division or a remainder by a power of two, its
// DISCARDs, its returns at a function's end, its tests of a condition against zero and its jumps over an else.

#ifndef BUSTER_C_TAPE_STREAM_SINK_C
#define BUSTER_C_TAPE_STREAM_SINK_C

#if BUSTER_TAPE_STREAM

// The unit's columns: address space from the compile's arena, of which only what is written costs anything.
#define BUSTER_TAPE_STREAM_ENTRIES (UINT32_C(1) << 24)
#define BUSTER_TAPE_STREAM_LOCALS (UINT32_C(1) << 22)
#define BUSTER_TAPE_STREAM_CALLS (UINT32_C(1) << 22)
#define BUSTER_TAPE_STREAM_ARGUMENTS (UINT32_C(1) << 23)
#define BUSTER_TAPE_STREAM_FUNCTIONS (UINT32_C(1) << 20)
// A function's conversions waiting for their places.
#define BUSTER_TAPE_STREAM_INSERTS 4096u
// A local's number in its binding: TapeValue.sym's bits past the generator's own (BUSTER_TAPE_LOCAL_*), plus one, so
// that a temporary's slot (sym 0, tape_cc_spill_value) is no local.
#define BUSTER_TAPE_STREAM_LOCAL_SHIFT 8u
_Static_assert((BUSTER_TAPE_LOCAL_REGISTER | BUSTER_TAPE_LOCAL_ARRAY_PARAM | BUSTER_TAPE_LOCAL_CONST_ZERO | BUSTER_TAPE_LOCAL_CONST_KNOWN | BUSTER_TAPE_LOCAL_PARAM | BUSTER_TAPE_LOCAL_CONST_FOLDED | BUSTER_TAPE_LOCAL_CONST_POINTER) < (1u << BUSTER_TAPE_STREAM_LOCAL_SHIFT), "a local's number is past the binding's own bits");
#define BUSTER_TAPE_STREAM_FUNCTION_LOCALS ((UINT32_C(1) << (32u - BUSTER_TAPE_STREAM_LOCAL_SHIFT)) - 2u)

// A function's `&&`, `||` and `?:` between their arrival and their reduction, and the operators of one truth.
#define BUSTER_TAPE_STREAM_PENDING 256u
#define BUSTER_TAPE_STREAM_RUN 256u

// A function's hidden locals, which the lowering numbers after every declared one: a switch's value, and the two of a
// postfix `++` or `--` through an address (the address, then the old value). Each has an owner, the switch or the
// operator; until the function's end a hidden local is written as its owner's number doubled, plus one for an owner's
// second, with this bit.
#define BUSTER_TAPE_STREAM_OWNERS 512u
#define BUSTER_TAPE_STREAM_HIDDEN_LOCAL (UINT64_C(1) << 32)

#define BUSTER_TAPE_STREAM_NO_CLASS 0xffu

typedef enum TapeStreamState
{
    TAPE_STREAM_LAZY,
    TAPE_STREAM_EMITTED,
    TAPE_STREAM_PLACE_LOCAL,
    TAPE_STREAM_PLACE_GLOBAL,
    TAPE_STREAM_CALLEE,
    TAPE_STREAM_TRUTH,
    TAPE_STREAM_DESIGNATOR,
    TAPE_STREAM_ADDRESS,
    TAPE_STREAM_MEMORY,
    TAPE_STREAM_PLACE_MEMORY,
    TAPE_STREAM_UPDATE
} TapeStreamState;

// A designator's last step, the one the lowering writes out where the object is read (what comes before it is folded
// into the address).
typedef enum TapeStreamStep
{
    TAPE_STREAM_STEP_DEREF,        // `*` of an address constant: nothing more
    TAPE_STREAM_STEP_MEMBER,       // a member: CONST.U64 of its offset; PTR_ADD 1 (none at offset 0)
    TAPE_STREAM_STEP_INDEX         // a constant subscript: CONST.I64 of the index; PTR_ADD of the element's size
} TapeStreamStep;

// What a written value's last entries are, for a conversion that the lowering puts inside them (tape_stream_convert).
typedef enum TapeStreamJoin
{
    TAPE_STREAM_JOIN_NONE,
    TAPE_STREAM_JOIN_LOGICAL,      // `a && b`, `a || b`: ... JUMP_VALUE; CONST
    TAPE_STREAM_JOIN_CONDITIONAL   // `c ? x : y`: ... x; JUMP_VALUE; y
} TapeStreamJoin;

// A conditional's arms (TapeStreamSlot.arms).
#define BUSTER_TAPE_STREAM_ARM_FIRST_CONSTANT 1u   // its first arm is one CONST, before its JUMP_VALUE
#define BUSTER_TAPE_STREAM_ARM_SECOND_CONSTANT 2u  // its second arm is one CONST, its last entry
#define BUSTER_TAPE_STREAM_ARM_POINTER 4u          // an arm is a pointer
#define BUSTER_TAPE_STREAM_ARM_JOIN 8u             // an arm is itself a join

typedef enum TapeStreamLogic
{
    TAPE_STREAM_NOT,
    TAPE_STREAM_AND,
    TAPE_STREAM_OR,
    TAPE_STREAM_CONDITIONAL
} TapeStreamLogic;

typedef struct TapeStreamSlot TapeStreamSlot;
struct TapeStreamSlot
{
    uint32_t start;        // EMITTED, TRUTH, MEMORY, PLACE_MEMORY, UPDATE: its first entry
    uint32_t row;          // CALLEE: its call's row; PLACE_LOCAL: the local; PLACE_GLOBAL, DESIGNATOR, ADDRESS: the symbol;
                           // UPDATE: its target's local or symbol
    uint32_t jump;         // EMITTED, a join: its JUMP_VALUE; UPDATE: the entry after its old value's read
    uint8_t state;         // TapeStreamState
    uint8_t cls;           // EMITTED: the class its entries leave (VOID: nothing, a void call's or a cast to void's);
                           // a PLACE's and an UPDATE's: the target's class; TRUTH: the class of the value its operators test
    uint8_t join;          // EMITTED: TapeStreamJoin
    uint8_t arms;          // EMITTED, a conditional's join: BUSTER_TAPE_STREAM_ARM_*
    uint8_t step;          // DESIGNATOR: TapeStreamStep
    uint8_t target;        // UPDATE: what its target is (PLACE_LOCAL, PLACE_GLOBAL, PLACE_MEMORY)
    uint32_t stride;       // DESIGNATOR, an index step: the element's size
    int64_t offset;        // DESIGNATOR: the bytes from the symbol to where its last step starts; ADDRESS: to the address
    int64_t amount;        // DESIGNATOR: its last step's bytes (a member's offset) or its index
};

typedef struct TapeStreamInsert TapeStreamInsert;
struct TapeStreamInsert
{
    uint64_t value;        // (a jump's: its target, as the function's entries stand before any is put in)
    uint32_t at;           // an entry before this one of the unit's, as the entries stand before any is put in
    uint8_t kind;
    uint8_t cls;
    bool inside;           // a jump to `at` goes past it: it ends a join's last arm, or is a switch's dispatch
};

// A comma operator whose value isn't finished: the frame it is in (the operator stack's place and the frame's number
// there), and the value's place.
typedef struct TapeStreamComma TapeStreamComma;
struct TapeStreamComma
{
    uint32_t depth;
    uint32_t frame;
    uint32_t slot;
    uint32_t first;        // its left operand's first entry: the value's entries, once finished, start there
    bool effect;           // its left operand has an effect: a call or a store
};

// One operator of a truth (TAPE_STREAM_TRUTH), innermost first: a `!`, or a `&&` or `||` whose first operand has
// decided, by the branches of `chain`, where the operator's value is that operand's.
typedef struct TapeStreamTruth TapeStreamTruth;
struct TapeStreamTruth
{
    uint32_t chain;
    uint32_t test;         // nots != 0: its first operand's test, the CONST of CONST; NE; branch
    uint8_t kind;          // TapeStreamLogic
    uint8_t nots;          // its first operand was this many `!` of a value, taken as one branch: the form where the
                           // operator is a condition's. Where it is a value the lowering tests the negation's value,
                           // and tape_stream_truth_value rewrites the test
};

// A `&&`, `||` or `?:` whose first operand has been read and whose reduction hasn't come.
typedef struct TapeStreamPending TapeStreamPending;
struct TapeStreamPending
{
    uint32_t chain;        // the branches its first operand, or its condition, takes past the code that follows
    uint32_t start;        // the whole value's first entry
    uint32_t jump;         // a conditional past its colon: the jump over its second arm
    uint32_t test;         // a logical operator's TapeStreamTruth.test and nots
    uint8_t kind;          // TapeStreamLogic
    uint8_t nots;
    bool colon;
    uint8_t arm_class;     // a conditional's first arm's class, as it was written
    uint8_t arms;          // BUSTER_TAPE_STREAM_ARM_* of its first arm
    uint8_t arm_join;      // the first arm's TapeStreamJoin, and that join's jump and arms
    uint8_t arm_arms;
    uint32_t arm_jump;
    uint32_t arm_start;
};

// A control's row, beside the generator's (cc->controls): where its jumps go.
typedef struct TapeStreamControl TapeStreamControl;
struct TapeStreamControl
{
    uint32_t top;          // a loop's first entry: its condition's (while, for) or its body's (do); a switch's body's,
                           // where its dispatch goes
    uint32_t exits;        // an if's condition's branches, then its else's jump over; a loop's condition's and breaks';
                           // a switch's breaks
    uint32_t continues;    // a do's and a for's continues
    uint32_t local;        // a switch's value's local, its hidden number's low bits
    uint32_t fallback;     // a switch's default label's entry plus one, 0 before one
    uint8_t cls;           // a switch's value's class
    bool always;           // a while whose condition is a nonzero constant, a for without a condition
    bool broken;           // a break leaves the loop
    bool jumped;           // an else: no path goes on from its if's first branch
};

struct TapeStream
{
    // The unit's columns, every taken function's one after another.
    uint8_t* kinds;
    uint8_t* classes;
    uint64_t* values;
    uint32_t count;
    uint8_t* local_classes;
    uint8_t* local_flags;
    uint32_t local_count;
    uint32_t* call_targets;
    uint32_t* call_first;
    uint32_t* call_argument_counts;
    uint8_t* call_variadic;
    uint8_t* call_result_classes;
    uint32_t call_count;
    uint8_t* argument_classes;
    uint32_t argument_count;
    uint8_t* argument_scratch; // a function's arguments' classes in the order its calls closed
    uint32_t scratch_count;
    CTapeStreamFunction* functions;
    uint32_t function_count;

    // The function being compiled.
    const char* refusal;
    bool twice_declared;       // the unit has declared a returns_twice function (tape_stream_attribute)
    bool bracket_volatile;     // a volatile in an array's brackets since the last function's end (tape_stream_bracket)
    bool live;                 // inside a function the sink still takes
    bool inside;               // inside a function
    bool jumped;               // the last statement leaves no path on: one that follows is a statement the lowering
                               // drops (a return, a goto, a break, a continue; an if whose branches both do; a loop
                               // that nothing leaves)
    bool pending_always;
    uint8_t result_class;
    uint32_t entry_base;
    uint32_t local_base;
    uint32_t call_base;
    uint32_t argument_base;
    uint32_t parameter_count;
    uint32_t declared;         // the local the last declaration bound, and its place in the frame
    int32_t declared_base;
    uint32_t high;             // no place above this one has a mark
    uint32_t statement;        // the statement being read: its first token, and where its entries start
    uint32_t statement_top;
    uint32_t pending_exits;    // an if's or a while's condition's branches, until its control is pushed
    uint32_t pending_count;
    uint32_t run_count;        // the one truth's operators (a second truth's start writes the first's value)
    uint32_t label_count;
    uint32_t* label_entries;   // by the generator's label: its entry plus one, 0 before its definition
    uint32_t* label_chains;    // and the jumps to it until then
    uint32_t* case_entries;    // by the generator's case (cc->cases): its entry
    uint32_t test;             // tape_stream_branch's last test's CONST
    uint32_t owner_count;      // the function's owners of hidden locals: where each one's entries start, and its
    uint32_t owner_starts[BUSTER_TAPE_STREAM_OWNERS];      // locals' classes (VOID: no second local)
    uint8_t owner_classes[BUSTER_TAPE_STREAM_OWNERS][2];
    uint32_t frame_serial;     // the operator stack's frames, numbered as they are pushed, by their place there
    uint32_t comma_count;      // the comma operators whose value isn't finished, the deepest frame's last
    uint32_t frame_ids[BUSTER_TAPE_OP_STACK];
    TapeStreamComma commas[BUSTER_TAPE_OP_STACK];
    uint32_t insert_count;
    TapeStreamInsert inserts[BUSTER_TAPE_STREAM_INSERTS];
    TapeStreamSlot slots[BUSTER_TAPE_VALUE_STACK];
    TapeStreamPending pending[BUSTER_TAPE_STREAM_PENDING];
    TapeStreamTruth run[BUSTER_TAPE_STREAM_RUN];
    TapeStreamControl controls[BUSTER_TAPE_CONTROL_STACK];
};

// A type's class in the stream: the integers by width and signedness, a pointer U64, void; NO_CLASS for what this slice
// doesn't write (_Bool, floating types, records, arrays, functions, bit-fields, 128-bit integers).
static const uint8_t tape_stream_classes[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_VOID] = BUSTER_C_TAPE_TYPED_CLASS_VOID,
    [TAPE_CLASS_I8] = BUSTER_C_TAPE_TYPED_CLASS_I8,
    [TAPE_CLASS_U8] = BUSTER_C_TAPE_TYPED_CLASS_U8,
    [TAPE_CLASS_I16] = BUSTER_C_TAPE_TYPED_CLASS_I16,
    [TAPE_CLASS_U16] = BUSTER_C_TAPE_TYPED_CLASS_U16,
    [TAPE_CLASS_I32] = BUSTER_C_TAPE_TYPED_CLASS_I32,
    [TAPE_CLASS_U32] = BUSTER_C_TAPE_TYPED_CLASS_U32,
    [TAPE_CLASS_I64] = BUSTER_C_TAPE_TYPED_CLASS_I64,
    [TAPE_CLASS_U64] = BUSTER_C_TAPE_TYPED_CLASS_U64,
    [TAPE_CLASS_PTR] = BUSTER_C_TAPE_TYPED_CLASS_U64,
    [TAPE_CLASS_BOOL] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_F32] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_F64] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_F80] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_RECORD] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_ARRAY] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_FUNCTION] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_BITFIELD] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_UNSUPPORTED] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_I128] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_U128] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_F128] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_CF32] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_CF64] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_CF80] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_BITINT] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_HALF] = BUSTER_TAPE_STREAM_NO_CLASS,
};
// The integer classes' numbers are the generator's own, so its promotions and usual conversions give the stream's.
_Static_assert(TAPE_CLASS_I8 == BUSTER_C_TAPE_TYPED_CLASS_I8 && TAPE_CLASS_U64 == BUSTER_C_TAPE_TYPED_CLASS_U64 && TAPE_CLASS_I32 == BUSTER_C_TAPE_TYPED_CLASS_I32, "the integer classes share their numbers");

// A binary operator's kind; 0 for one the sink doesn't write.
static const uint8_t tape_stream_binary_kinds[TAPE_KIND_COUNT] = {
    [TAPE_STAR] = BUSTER_C_TAPE_TYPED_MUL,
    [TAPE_SLASH] = BUSTER_C_TAPE_TYPED_DIV,
    [TAPE_PERCENT] = BUSTER_C_TAPE_TYPED_MOD,
    [TAPE_PLUS] = BUSTER_C_TAPE_TYPED_ADD,
    [TAPE_MINUS] = BUSTER_C_TAPE_TYPED_SUB,
    [TAPE_SHL] = BUSTER_C_TAPE_TYPED_SHL,
    [TAPE_SHR] = BUSTER_C_TAPE_TYPED_SHR,
    [TAPE_AMP] = BUSTER_C_TAPE_TYPED_AND,
    [TAPE_CARET] = BUSTER_C_TAPE_TYPED_XOR,
    [TAPE_PIPE] = BUSTER_C_TAPE_TYPED_OR,
    [TAPE_LT] = BUSTER_C_TAPE_TYPED_LT,
    [TAPE_GT] = BUSTER_C_TAPE_TYPED_GT,
    [TAPE_LE] = BUSTER_C_TAPE_TYPED_LE,
    [TAPE_GE] = BUSTER_C_TAPE_TYPED_GE,
    [TAPE_EQ] = BUSTER_C_TAPE_TYPED_EQ,
    [TAPE_NE] = BUSTER_C_TAPE_TYPED_NE,
};

static inline uint32_t tape_stream_class(const TapeCC* cc, uint32_t type)
{
    return tape_stream_classes[tape_cc_class(cc, type)];
}

static inline bool tape_stream_class_scalar(uint32_t cls)
{
    return cls >= BUSTER_C_TAPE_TYPED_CLASS_I8 && cls <= BUSTER_C_TAPE_TYPED_CLASS_U64;
}

static inline bool tape_stream_class_signed(uint32_t cls)
{
    return cls == BUSTER_C_TAPE_TYPED_CLASS_I8 || cls == BUSTER_C_TAPE_TYPED_CLASS_I16 || cls == BUSTER_C_TAPE_TYPED_CLASS_I32 || cls == BUSTER_C_TAPE_TYPED_CLASS_I64;
}

// An integer class promoted: a class narrower than int is int's.
static inline uint32_t tape_stream_promote(uint32_t cls)
{
    return cls < BUSTER_C_TAPE_TYPED_CLASS_I32 ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_I32 : cls;
}

// A constant's value as an entry of `cls` holds it: its low bits sign- or zero-extended to 64.
static inline uint64_t tape_stream_constant(uint32_t cls, int64_t value)
{
    int64_t result = value;
    switch (cls)
    {
        case BUSTER_C_TAPE_TYPED_CLASS_I8: result = (int8_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_U8: result = (uint8_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_I16: result = (int16_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_U16: result = (uint16_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_I32: result = (int32_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_U32: result = (uint32_t)value; break;
        default: break;
    }
    return (uint64_t)result;
}

// The sink where a function it still takes is being compiled, or NULL: every hook's first test. In code the generator
// doesn't keep (its dead spans: an unevaluated operand, a constant expression's, the operand a constant decides) no hook
// writes or marks anything: the generator leaves a constant where the span's value was, which the sink reads as one, as
// the lowering folds it. (The operators a constant decides are refused where they arrive, before their dead operand.)
// A unit that left the path has no stream.
// (Every hook starts here, so a comma operator's value is finished before the first hook after its frame closed:
// tape_stream_commas.)
static void tape_stream_commas(TapeCC* cc, TapeStream* s, bool current);

static inline TapeStream* tape_stream_live(TapeCC* cc)
{
    TapeStream* s = cc->compiled->stream;
    s = s != NULL && s->live && cc->bail == NULL && cc->dead == 0 ? s : NULL;
    if (s != NULL && __builtin_expect(s->comma_count != 0, 0))
    {
        tape_stream_commas(cc, s, false);
        s = s->live ? s : NULL;
    }
    return s;
}

static void tape_stream_refuse(TapeCC* cc, const char* reason)
{
    TapeStream* const s = cc->compiled->stream;
    if (s != NULL && s->live)
    {
        s->live = false;
        s->refusal = reason;
    }
}

static inline void tape_stream_entry(TapeCC* cc, TapeStream* s, uint32_t kind, uint32_t cls, uint64_t value)
{
    const uint32_t at = s->count;
    if (__builtin_expect(at >= BUSTER_TAPE_STREAM_ENTRIES, 0))
    {
        tape_stream_refuse(cc, "the unit's stream is full");
    }
    else
    {
        s->kinds[at] = (uint8_t)kind;
        s->classes[at] = (uint8_t)cls;
        s->values[at] = value;
        s->count = at + 1u;
    }
}

// A jump whose target isn't known yet: its value is the chain's link (the entry before it in the chain plus one, 0
// at its end) until tape_stream_patch gives every jump of the chain its target.
static inline void tape_stream_jump(TapeCC* cc, TapeStream* s, uint32_t kind, uint32_t cls, uint32_t* chain)
{
    const uint32_t at = s->count;
    tape_stream_entry(cc, s, kind, cls, *chain);
    if (s->count != at)
    {
        *chain = at + 1u;
    }
}

// A jump's target: an entry's place in its function.
static inline void tape_stream_target(TapeStream* s, uint32_t at, uint32_t target)
{
    if (at < s->count)
    {
        s->values[at] = target - s->entry_base;
    }
}

static void tape_stream_patch(TapeStream* s, uint32_t chain, uint32_t target)
{
    while (chain != 0)
    {
        const uint32_t at = chain - 1u;
        chain = (uint32_t)s->values[at];
        s->values[at] = target - s->entry_base;
    }
}

static uint32_t tape_stream_join(TapeStream* s, uint32_t a, uint32_t b)
{
    uint32_t result = a;
    if (a == 0)
    {
        result = b;
    }
    else if (b != 0)
    {
        uint32_t tail = a;
        while (s->values[tail - 1u] != 0)
        {
            tail = (uint32_t)s->values[tail - 1u];
        }
        s->values[tail - 1u] = b;
    }
    return result;
}

// The marks above the generator's top are of values it has popped.
static inline void tape_stream_settle(TapeCC* cc, TapeStream* s)
{
    const uint32_t top = (uint32_t)(cc->vtop - cc->values);
    while (s->high > top)
    {
        s->slots[s->high].state = TAPE_STREAM_LAZY;
        s->high -= 1u;
    }
}

static inline void tape_stream_mark(TapeStream* s, uint32_t index, uint32_t state, uint32_t cls)
{
    s->slots[index].state = (uint8_t)state;
    s->slots[index].cls = (uint8_t)cls;
    s->slots[index].join = TAPE_STREAM_JOIN_NONE;
    s->high = index > s->high ? index : s->high;
}

// The symbol of a value that is a whole global object: named directly, or, one another module may define in
// position-independent code, by its address from the GOT in a register (the generator keeps the symbol on that indirect
// value, and no other indirect value of a function the sink takes has one). 0 for anything else, a thread-local too.
static inline uint32_t tape_stream_global(const TapeCC* cc, const TapeValue* v)
{
    const bool object = v->kind == TAPE_VALUE_GLOBAL || (v->kind == TAPE_VALUE_IND && v->index == 0);
    return object && v->disp == 0 && cc->compiled->syms[v->sym].tls == 0 ? v->sym : 0u;
}

// The symbol of a value that is a whole object the unit names at file scope: tape_stream_global's, with a name (a string
// literal's symbol and a section's have none) and no function. 0 for anything else.
static inline uint32_t tape_stream_object(const TapeCC* cc, const TapeValue* v)
{
    const uint32_t sym = tape_stream_global(cc, v);
    return sym != 0 && cc->compiled->syms[sym].ident != 0 && tape_cc_class(cc, v->type) != TAPE_CLASS_FUNCTION ? sym : 0u;
}

// A type's class as a value's: an array's is its address's.
static inline uint32_t tape_stream_value_class(const TapeCC* cc, uint32_t type)
{
    const uint32_t tc = tape_cc_class(cc, type);
    return tc == TAPE_CLASS_ARRAY ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_U64 : (uint32_t)tape_stream_classes[tc];
}

// Whether a mark's value has entries in the stream.
static inline bool tape_stream_written(uint32_t state)
{
    return state == TAPE_STREAM_EMITTED || state == TAPE_STREAM_TRUTH || state == TAPE_STREAM_MEMORY || state == TAPE_STREAM_PLACE_MEMORY || state == TAPE_STREAM_UPDATE;
}

// The class of the value at place `index` before any conversion: a written one's as it was written (a truth's is an
// int), any other's by its type.
static inline uint32_t tape_stream_own(const TapeCC* cc, const TapeStream* s, uint32_t index)
{
    const TapeStreamSlot* const slot = s->slots + index;
    return slot->state == TAPE_STREAM_EMITTED ? (uint32_t)slot->cls
                                              : (slot->state == TAPE_STREAM_TRUTH ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_I32 : tape_stream_value_class(cc, cc->values[index].type));
}

// A designator's whole offset from its symbol.
static inline int64_t tape_stream_total(const TapeStreamSlot* slot)
{
    const int64_t step = slot->step == TAPE_STREAM_STEP_INDEX ? slot->amount * (int64_t)slot->stride : (slot->step == TAPE_STREAM_STEP_MEMBER ? slot->amount : 0);
    return slot->offset + step;
}

static inline void tape_stream_mark_designator(TapeStream* s, uint32_t index, uint32_t symbol, int64_t offset, uint32_t step, int64_t amount, uint32_t stride)
{
    TapeStreamSlot* const slot = s->slots + index;
    tape_stream_mark(s, index, TAPE_STREAM_DESIGNATOR, BUSTER_TAPE_STREAM_NO_CLASS);
    slot->row = symbol;
    slot->offset = offset;
    slot->step = (uint8_t)step;
    slot->amount = amount;
    slot->stride = stride;
}

static inline void tape_stream_mark_address(TapeStream* s, uint32_t index, uint32_t symbol, int64_t offset)
{
    TapeStreamSlot* const slot = s->slots + index;
    tape_stream_mark(s, index, TAPE_STREAM_ADDRESS, BUSTER_C_TAPE_TYPED_CLASS_U64);
    slot->row = symbol;
    slot->offset = offset;
}

// Whether the place at `index` is an object at a constant offset of a named global, of which nothing is written: the
// global named directly (lazy), or a designator. Its symbol and its offset.
static bool tape_stream_static_place(const TapeCC* cc, const TapeStream* s, uint32_t index, uint32_t* symbol, int64_t* offset)
{
    const TapeStreamSlot* const slot = s->slots + index;
    bool found = false;
    if (slot->state == TAPE_STREAM_DESIGNATOR)
    {
        *symbol = slot->row;
        *offset = tape_stream_total(slot);
        found = true;
    }
    else if (slot->state == TAPE_STREAM_LAZY)
    {
        *symbol = tape_stream_object(cc, cc->values + index);
        *offset = 0;
        found = *symbol != 0;
    }
    return found;
}

// Whether the value at `index` is an address constant, of which nothing is written: an ADDRESS, or an array that is
// such a place (its decay). Its symbol and its offset.
static bool tape_stream_static_pointer(const TapeCC* cc, const TapeStream* s, uint32_t index, uint32_t* symbol, int64_t* offset)
{
    const TapeStreamSlot* const slot = s->slots + index;
    bool found = false;
    if (slot->state == TAPE_STREAM_ADDRESS)
    {
        *symbol = slot->row;
        *offset = slot->offset;
        found = true;
    }
    else if (tape_cc_class(cc, cc->values[index].type) == TAPE_CLASS_ARRAY)
    {
        found = tape_stream_static_place(cc, s, index, symbol, offset);
    }
    return found;
}

// An address constant's entries, the lowering's folded form: the symbol's address, and the offset added where it has
// one.
static void tape_stream_address_entries(TapeCC* cc, TapeStream* s, uint32_t symbol, int64_t offset)
{
    tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_GLOBAL_ADDRESS, BUSTER_C_TAPE_TYPED_CLASS_U64, symbol);
    if (offset != 0)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I64, (uint64_t)offset);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_PTR_ADD, BUSTER_C_TAPE_TYPED_CLASS_U64, 1);
    }
}

// The size of what a pointer's or an array's type steps over (GNU C: one byte for void); 0 for a type without one,
// where the sink writes no arithmetic.
static inline uint32_t tape_stream_stride(const TapeCC* cc, uint32_t type)
{
    const uint32_t pointee = tape_cc_pointee(cc, type);
    const uint32_t pc = tape_cc_class(cc, pointee);
    return pc == TAPE_CLASS_FUNCTION ? 0u : (tape_cc_type_complete(cc, pointee) ? tape_cc_size(cc, pointee) : (uint32_t)(pc == TAPE_CLASS_VOID));
}

// A lazy value's entry, as `to` (NO_CLASS: its own class): a constant's CONST at that class, or a local's or a global's
// read and its conversion; a global array named directly is its address. The class it leaves, or NO_CLASS where the
// sink doesn't follow the value (and has refused).
static uint32_t tape_stream_leaf(TapeCC* cc, TapeStream* s, const TapeValue* v, uint32_t to)
{
    const uint32_t cls = tape_stream_class(cc, v->type);
    uint32_t result = BUSTER_TAPE_STREAM_NO_CLASS;
    if (tape_cc_class(cc, v->type) == TAPE_CLASS_ARRAY)
    {
        const uint32_t symbol = tape_stream_object(cc, v);
        if (symbol == 0)
        {
            tape_stream_refuse(cc, "a value the sink doesn't follow");
        }
        else if (to != BUSTER_TAPE_STREAM_NO_CLASS && to != BUSTER_C_TAPE_TYPED_CLASS_U64)
        {
            tape_stream_refuse(cc, "an address constant converted to an integer");
        }
        else
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_GLOBAL_ADDRESS, BUSTER_C_TAPE_TYPED_CLASS_U64, symbol);
            result = BUSTER_C_TAPE_TYPED_CLASS_U64;
        }
    }
    else if (!tape_stream_class_scalar(cls))
    {
        tape_stream_refuse(cc, "a value of a class the sink doesn't write");
    }
    else if (v->kind == TAPE_VALUE_IMM)
    {
        result = to != BUSTER_TAPE_STREAM_NO_CLASS ? to : cls;
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, result, tape_stream_constant(result, v->imm));
    }
    else if ((tape_cc_own_qualifiers(v->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
    {
        tape_stream_refuse(cc, "a volatile object");
    }
    else if (v->kind == TAPE_VALUE_LOCAL && (v->sym >> BUSTER_TAPE_STREAM_LOCAL_SHIFT) != 0)
    {
        const uint32_t local = (v->sym >> BUSTER_TAPE_STREAM_LOCAL_SHIFT) - 1u;
        if (local >= s->local_count - s->local_base || s->local_classes[s->local_base + local] != cls)
        {
            tape_stream_refuse(cc, "a local read as another class than its own");
        }
        else
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOCAL, cls, local);
            result = cls;
        }
    }
    else if (tape_stream_global(cc, v) != 0)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_GLOBAL, cls, v->sym);
        result = cls;
    }
    else
    {
        tape_stream_refuse(cc, "a value the sink doesn't follow");
    }
    if (result != BUSTER_TAPE_STREAM_NO_CLASS && to != BUSTER_TAPE_STREAM_NO_CLASS && result != to)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, to, 0);
        result = to;
    }
    return result;
}

// An entry for the function's end to put in before entry `at`: a conversion found late, a test's rewrite, a switch's
// dispatch. Those of one place stay in the order they come.
static void tape_stream_insert(TapeCC* cc, TapeStream* s, uint32_t at, uint32_t kind, uint32_t cls, uint64_t value, bool inside)
{
    if (s->insert_count < BUSTER_TAPE_STREAM_INSERTS)
    {
        s->inserts[s->insert_count] = (TapeStreamInsert){ .value = value, .at = at, .kind = (uint8_t)kind, .cls = (uint8_t)cls, .inside = inside };
        s->insert_count += 1u;
    }
    else
    {
        tape_stream_refuse(cc, "more late entries than the sink keeps");
    }
}

// The truth at place `index` as a value of class `to` (NO_CLASS: an int): its operators' entries, innermost first,
// after the value they test. A `!` is that value compared with zero; a `&&` or `||` is the value's truth carried to a
// join where its first operand's branches arrive with the operator's constant. A conversion of the whole goes into the
// outermost join's arms, as the lowering has it. The truth's entries are the stream's last: every write of another
// value writes this one first (tape_stream_flush_below).
static uint32_t tape_stream_truth_value(TapeCC* cc, TapeStream* s, uint32_t index, uint32_t to)
{
    TapeStreamSlot* const slot = s->slots + index;
    const uint32_t wanted = to != BUSTER_TAPE_STREAM_NO_CLASS ? to : (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_I32;
    const uint32_t start = slot->start;
    uint32_t cls = slot->cls;
    uint32_t jump = 0;
    bool joined = false;
    for (uint32_t i = 0; i < s->run_count && s->live; i += 1)
    {
        const TapeStreamTruth item = s->run[i];
        const bool last = i + 1u == s->run_count;
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, 0);
        if (item.kind == TAPE_STREAM_NOT)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_EQ, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
            cls = BUSTER_C_TAPE_TYPED_CLASS_I32;
            joined = false;
        }
        else
        {
            if (item.nots != 0)
            {
                // Its first operand, `!x`, was written as a condition's branch: x; CONST; NE; branch the other way.
                // A value's is the negation's value tested: x; CONST; EQ, once more for each further `!`, then
                // CONST; NE; branch.
                s->kinds[item.test + 1u] = BUSTER_C_TAPE_TYPED_EQ;
                s->kinds[item.test + 2u] = item.kind == TAPE_STREAM_AND ? BUSTER_C_TAPE_TYPED_BRANCH_FALSE : BUSTER_C_TAPE_TYPED_BRANCH_TRUE;
                for (uint32_t n = 1; n < item.nots; n += 1)
                {
                    tape_stream_insert(cc, s, item.test + 2u, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I32, 0, false);
                    tape_stream_insert(cc, s, item.test + 2u, BUSTER_C_TAPE_TYPED_EQ, BUSTER_C_TAPE_TYPED_CLASS_I32, 0, false);
                }
                tape_stream_insert(cc, s, item.test + 2u, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I32, 0, false);
                tape_stream_insert(cc, s, item.test + 2u, BUSTER_C_TAPE_TYPED_NE, BUSTER_C_TAPE_TYPED_CLASS_I32, 0, false);
            }
            const uint32_t arm = last ? wanted : (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_I32;
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_NE, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
            if (arm != BUSTER_C_TAPE_TYPED_CLASS_I32)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, arm, 0);
            }
            jump = s->count;
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_JUMP_VALUE, arm, 0);
            tape_stream_patch(s, item.chain, s->count);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, arm, item.kind == TAPE_STREAM_OR);
            tape_stream_target(s, jump, s->count);
            cls = arm;
            joined = arm == BUSTER_C_TAPE_TYPED_CLASS_I32;
        }
    }
    if (s->live && cls != wanted)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, wanted, 0);
        cls = wanted;
        joined = false;
    }
    s->run_count = 0;
    tape_stream_mark(s, index, TAPE_STREAM_EMITTED, cls);
    slot->start = start;
    if (joined)
    {
        slot->join = TAPE_STREAM_JOIN_LOGICAL;
        slot->jump = jump;
    }
    return s->live ? cls : (uint32_t)BUSTER_TAPE_STREAM_NO_CLASS;
}

// The place or the address constant at `index` becomes a written value, its entries the stream's last. An address
// constant's are the folded form. A designator's object is read as the lowering reads one: the symbol's address with
// the offset before the last step folded, the step, a LOAD; an array's is its address, folded whole. An object whose
// address is written takes a LOAD (an array none: its address is its value). The class it leaves; NO_CLASS where the
// function was refused.
static uint32_t tape_stream_read(TapeCC* cc, TapeStream* s, uint32_t index)
{
    TapeStreamSlot* const slot = s->slots + index;
    const uint32_t type = cc->values[index].type;
    const bool array = tape_cc_class(cc, type) == TAPE_CLASS_ARRAY;
    const uint32_t cls = tape_stream_value_class(cc, type);
    const uint32_t start = slot->state == TAPE_STREAM_MEMORY ? slot->start : s->count;
    uint32_t result = BUSTER_TAPE_STREAM_NO_CLASS;
    if (slot->state == TAPE_STREAM_ADDRESS)
    {
        tape_stream_address_entries(cc, s, slot->row, slot->offset);
        result = BUSTER_C_TAPE_TYPED_CLASS_U64;
    }
    else if (!tape_stream_class_scalar(cls))
    {
        tape_stream_refuse(cc, "a value of a class the sink doesn't write");
    }
    else if (!array && (tape_cc_own_qualifiers(type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
    {
        tape_stream_refuse(cc, "a volatile object");
    }
    else if (slot->state == TAPE_STREAM_DESIGNATOR && array)
    {
        tape_stream_address_entries(cc, s, slot->row, tape_stream_total(slot));
        result = cls;
    }
    else if (slot->state == TAPE_STREAM_DESIGNATOR)
    {
        tape_stream_address_entries(cc, s, slot->row, slot->offset);
        if (slot->step == TAPE_STREAM_STEP_MEMBER && slot->amount != 0)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_U64, (uint64_t)slot->amount);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_PTR_ADD, BUSTER_C_TAPE_TYPED_CLASS_U64, 1);
        }
        else if (slot->step == TAPE_STREAM_STEP_INDEX)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I64, (uint64_t)slot->amount);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_PTR_ADD, BUSTER_C_TAPE_TYPED_CLASS_U64, slot->stride);
        }
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOAD, cls, 0);
        result = cls;
    }
    else
    {
        if (!array)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOAD, cls, 0);
        }
        result = cls;
    }
    if (result != BUSTER_TAPE_STREAM_NO_CLASS)
    {
        tape_stream_mark(s, index, TAPE_STREAM_EMITTED, result);
        slot->start = start;
    }
    return s->live ? result : (uint32_t)BUSTER_TAPE_STREAM_NO_CLASS;
}

static inline bool tape_stream_unread(uint32_t state)
{
    return state == TAPE_STREAM_DESIGNATOR || state == TAPE_STREAM_ADDRESS || state == TAPE_STREAM_MEMORY;
}

// Where the value at place `index` starts in the stream: its first entry if any is written (an object through memory:
// its address's), else the stream's end, where its entries will be.
static inline uint32_t tape_stream_first(const TapeStream* s, uint32_t index)
{
    const uint32_t state = s->slots[index].state;
    return state == TAPE_STREAM_LAZY || state == TAPE_STREAM_DESIGNATOR || state == TAPE_STREAM_ADDRESS ? s->count : s->slots[index].start;
}

// Every value under place `top` that isn't written yet is, lowest first, at its own class: a lazy one, a truth as its
// value, a place's object read, an address constant.
static void tape_stream_flush_below(TapeCC* cc, TapeStream* s, uint32_t top)
{
    for (uint32_t i = 1; i < top && s->live; i += 1)
    {
        TapeStreamSlot* const slot = s->slots + i;
        if (slot->state == TAPE_STREAM_LAZY)
        {
            slot->start = s->count;
            const uint32_t cls = tape_stream_leaf(cc, s, cc->values + i, BUSTER_TAPE_STREAM_NO_CLASS);
            tape_stream_mark(s, i, TAPE_STREAM_EMITTED, cls);
        }
        else if (slot->state == TAPE_STREAM_TRUTH)
        {
            (void)tape_stream_truth_value(cc, s, i, BUSTER_TAPE_STREAM_NO_CLASS);
        }
        else if (tape_stream_unread(slot->state))
        {
            (void)tape_stream_read(cc, s, i);
        }
    }
}

// A written value, the entries from `value->start` to `end`, converted to class `to`. Where they are the stream's last
// the CONVERT follows them; else it waits for the function's end in the list of inserts. The lowering's forms: a single
// CONST is rewritten (a constant's conversion folds); a logical operator's conversion goes before its JUMP_VALUE and
// into its constant; a conditional's with an integer constant for an arm goes into both arms.
static void tape_stream_convert(TapeCC* cc, TapeStream* s, const TapeStreamSlot* value, uint32_t end, uint32_t to)
{
    const uint32_t start = value->start;
    const uint32_t jump = value->jump;
    if (end - start == 1u && s->kinds[start] == BUSTER_C_TAPE_TYPED_CONST)
    {
        s->classes[start] = (uint8_t)to;
        s->values[start] = tape_stream_constant(to, (int64_t)s->values[start]);
    }
    else if (value->join == TAPE_STREAM_JOIN_LOGICAL && jump + 2u == end)
    {
        tape_stream_insert(cc, s, jump, BUSTER_C_TAPE_TYPED_CONVERT, to, 0, false);
        s->classes[jump] = (uint8_t)to;
        s->classes[jump + 1u] = (uint8_t)to;
    }
    else if (value->join == TAPE_STREAM_JOIN_CONDITIONAL && (value->arms & (BUSTER_TAPE_STREAM_ARM_FIRST_CONSTANT | BUSTER_TAPE_STREAM_ARM_SECOND_CONSTANT)) != 0 &&
             (value->arms & BUSTER_TAPE_STREAM_ARM_POINTER) == 0)
    {
        if ((value->arms & BUSTER_TAPE_STREAM_ARM_JOIN) != 0)
        {
            tape_stream_refuse(cc, "a conversion of a conditional whose arm is itself a join");
        }
        else
        {
            if ((value->arms & BUSTER_TAPE_STREAM_ARM_FIRST_CONSTANT) != 0)
            {
                s->classes[jump - 1u] = (uint8_t)to;
                s->values[jump - 1u] = tape_stream_constant(to, (int64_t)s->values[jump - 1u]);
            }
            else
            {
                tape_stream_insert(cc, s, jump, BUSTER_C_TAPE_TYPED_CONVERT, to, 0, false);
            }
            s->classes[jump] = (uint8_t)to;
            if ((value->arms & BUSTER_TAPE_STREAM_ARM_SECOND_CONSTANT) != 0)
            {
                s->classes[end - 1u] = (uint8_t)to;
                s->values[end - 1u] = tape_stream_constant(to, (int64_t)s->values[end - 1u]);
            }
            else if (end == s->count)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, to, 0);
                tape_stream_target(s, jump, s->count);
            }
            else
            {
                tape_stream_insert(cc, s, end, BUSTER_C_TAPE_TYPED_CONVERT, to, 0, true);
            }
        }
    }
    else if (end == s->count)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, to, 0);
    }
    else
    {
        tape_stream_insert(cc, s, end, BUSTER_C_TAPE_TYPED_CONVERT, to, 0, false);
    }
}

// The value at place `index` at class `to` (NO_CLASS: its own): written if it wasn't, and converted. The class it
// leaves; NO_CLASS where the function was refused. (What lies under it is written already, or is the caller's to
// order: tape_stream_operand's is the usual way in.)
static uint32_t tape_stream_value(TapeCC* cc, TapeStream* s, uint32_t index, uint32_t to)
{
    TapeStreamSlot* const slot = s->slots + index;
    uint32_t result = BUSTER_TAPE_STREAM_NO_CLASS;
    if (s->live && tape_stream_unread(slot->state))
    {
        (void)tape_stream_read(cc, s, index);
    }
    if (!s->live)
    {
    }
    else if (slot->state == TAPE_STREAM_LAZY)
    {
        slot->start = s->count;
        result = tape_stream_leaf(cc, s, cc->values + index, to);
        tape_stream_mark(s, index, TAPE_STREAM_EMITTED, result);
    }
    else if (slot->state == TAPE_STREAM_TRUTH)
    {
        result = tape_stream_truth_value(cc, s, index, to);
    }
    else if (slot->state != TAPE_STREAM_EMITTED || slot->cls == BUSTER_C_TAPE_TYPED_CLASS_VOID)
    {
        tape_stream_refuse(cc, "an operand that is no value");
    }
    else if (to == BUSTER_TAPE_STREAM_NO_CLASS || slot->cls == to)
    {
        result = slot->cls;
    }
    else
    {
        // Its entries end where the next written value's start, or at the stream's end.
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        uint32_t end = s->count;
        for (uint32_t i = top; i > index; i -= 1)
        {
            if (tape_stream_written(s->slots[i].state))
            {
                end = s->slots[i].start;
            }
        }
        // (A single CONST that is the stream's last entry takes a CONVERT, as the first slice wrote it.)
        if (end == s->count && slot->join == TAPE_STREAM_JOIN_NONE)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, to, 0);
        }
        else
        {
            tape_stream_convert(cc, s, slot, end, to);
        }
        slot->cls = (uint8_t)to;
        slot->join = TAPE_STREAM_JOIN_NONE;
        result = s->live ? to : (uint32_t)BUSTER_TAPE_STREAM_NO_CLASS;
    }
    return result;
}

// The value at place `index` as an operand of class `to` (NO_CLASS: of its own), after everything under it.
static uint32_t tape_stream_operand(TapeCC* cc, TapeStream* s, uint32_t index, uint32_t to)
{
    tape_stream_flush_below(cc, s, index);
    return tape_stream_value(cc, s, index, to);
}

// The comma operators whose frame has closed, and with `current` the top frame's own (its value ends before the frame
// does at the next comma and at a conditional's colon): each one's value is finished. The lowering's comma is a value
// like any other: a logical operator there is carried to its join, not branched on, and no conversion goes into its
// arms or into a conditional's. A constant there is the lowering's to fold: after an operand without an effect (no call
// and no store among its entries) the whole comma is the constant, left operand and all, which the sink has already
// written, so the function is refused. After one with an effect the constant is written where the comma ends, a value
// nothing folds with, as the lowering writes it; only a logical operator or a conditional deciding on it is still
// folded there, and those refuse the generator's constant whatever the sink wrote.
static void tape_stream_commas(TapeCC* cc, TapeStream* s, bool current)
{
    tape_stream_settle(cc, s);
    const uint32_t depth = (uint32_t)(cc->otop - cc->ops);
    const uint32_t top = (uint32_t)(cc->vtop - cc->values);
    bool running = true;
    while (running && s->comma_count != 0 && s->live)
    {
        const TapeStreamComma comma = s->commas[s->comma_count - 1u];
        const bool open = comma.depth <= depth && s->frame_ids[comma.depth] == comma.frame;
        running = !open || (current && comma.depth == depth);
        if (running)
        {
            s->comma_count -= 1u;
            if (comma.slot != 0 && comma.slot <= top)
            {
                TapeStreamSlot* const slot = s->slots + comma.slot;
                const TapeValue* const v = cc->values + comma.slot;
                const uint32_t tc = tape_cc_class(cc, v->type);
                const bool address = tc == TAPE_CLASS_ARRAY || tc == TAPE_CLASS_FUNCTION;
                const bool constant = (slot->state == TAPE_STREAM_LAZY && (v->kind == TAPE_VALUE_IMM || address)) || slot->state == TAPE_STREAM_ADDRESS || (slot->state == TAPE_STREAM_DESIGNATOR && address);
                if (constant && comma.effect)
                {
                    (void)tape_stream_operand(cc, s, comma.slot, BUSTER_TAPE_STREAM_NO_CLASS);
                }
                else if (constant)
                {
                    tape_stream_refuse(cc, "a comma whose value is a constant after an operand without an effect");
                }
                else if (slot->state == TAPE_STREAM_TRUTH)
                {
                    (void)tape_stream_operand(cc, s, comma.slot, BUSTER_TAPE_STREAM_NO_CLASS);
                    slot->join = TAPE_STREAM_JOIN_NONE;
                }
                else if ((slot->state == TAPE_STREAM_LAZY || slot->state == TAPE_STREAM_DESIGNATOR || slot->state == TAPE_STREAM_MEMORY) && tape_stream_class_scalar(tape_stream_value_class(cc, v->type)))
                {
                    // Written where the comma ends, as the lowering writes it: a conversion of what lies under the comma
                    // goes before its left operand's entries (tape_stream_value finds them by the value's start).
                    (void)tape_stream_operand(cc, s, comma.slot, BUSTER_TAPE_STREAM_NO_CLASS);
                }
                else if (slot->state == TAPE_STREAM_EMITTED)
                {
                    slot->join = TAPE_STREAM_JOIN_NONE;
                }
                if (s->live && tape_stream_written(slot->state) && slot->start > comma.first)
                {
                    slot->start = comma.first;
                }
            }
        }
    }
}

// The value at place `index` as a condition: its entries, a test against zero, and a branch taken where its truth is
// `sense`, added to `*chain`; control falls through otherwise. A truth is its operators' branches instead: a `!` turns
// the sense, and a `&&` or `||` whose first operand decided sends that operand's branches to the chain, or past the
// test. `root`: a statement's or a conditional's own condition, where a negation alone is a value tested (the
// lowering's form). The count of `!` of a plain value taken as one branch (0: the operand was none), whose test's
// CONST is s->test.
static uint32_t tape_stream_branch(TapeCC* cc, TapeStream* s, uint32_t index, bool sense, uint32_t* chain, bool root)
{
    tape_stream_flush_below(cc, s, index);
    TapeStreamSlot* const slot = s->slots + index;
    uint32_t absorbed = 0;
    uint32_t cls = BUSTER_TAPE_STREAM_NO_CLASS;
    bool taken = sense;
    if (!s->live)
    {
    }
    else if (slot->state == TAPE_STREAM_TRUTH)
    {
        bool levels = false;
        for (uint32_t i = 0; i < s->run_count; i += 1)
        {
            levels |= s->run[i].kind != TAPE_STREAM_NOT;
        }
        if (root && !levels)
        {
            cls = tape_stream_truth_value(cc, s, index, BUSTER_TAPE_STREAM_NO_CLASS);
        }
        else
        {
            uint32_t past = 0;
            for (uint32_t i = s->run_count; i != 0; i -= 1)
            {
                const TapeStreamTruth item = s->run[i - 1u];
                if (item.kind == TAPE_STREAM_NOT)
                {
                    taken = !taken;
                }
                else if ((item.kind == TAPE_STREAM_OR) == taken)
                {
                    *chain = tape_stream_join(s, *chain, item.chain);
                }
                else
                {
                    past = tape_stream_join(s, past, item.chain);
                }
            }
            s->test = s->count;
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, slot->cls, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_NE, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
            tape_stream_jump(cc, s, taken ? BUSTER_C_TAPE_TYPED_BRANCH_TRUE : BUSTER_C_TAPE_TYPED_BRANCH_FALSE, BUSTER_C_TAPE_TYPED_CLASS_I32, chain);
            tape_stream_patch(s, past, s->count);
            absorbed = levels || !s->live ? 0u : s->run_count;
            s->run_count = 0;
            tape_stream_mark(s, index, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_I32);
        }
    }
    else
    {
        const uint32_t own = tape_stream_own(cc, s, index);
        uint32_t symbol = 0;
        int64_t offset = 0;
        if (tape_stream_static_pointer(cc, s, index, &symbol, &offset))
        {
            // (The lowering folds it: an object's address isn't null.)
            tape_stream_refuse(cc, "an address constant as a truth");
        }
        else if (!tape_stream_class_scalar(own))
        {
            tape_stream_refuse(cc, "a condition that isn't an integer or a pointer");
        }
        else
        {
            cls = tape_stream_operand(cc, s, index, tape_stream_promote(own));
        }
    }
    if (cls != BUSTER_TAPE_STREAM_NO_CLASS)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_NE, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
        tape_stream_jump(cc, s, sense ? BUSTER_C_TAPE_TYPED_BRANCH_TRUE : BUSTER_C_TAPE_TYPED_BRANCH_FALSE, BUSTER_C_TAPE_TYPED_CLASS_I32, chain);
    }
    return absorbed;
}

// A place's mark is taken away: the generator pops its value.
static inline void tape_stream_pop(TapeStream* s, uint32_t index)
{
    s->slots[index].state = TAPE_STREAM_LAZY;
}

static bool tape_stream_open(TapeCC* cc)
{
    TapeArena* const arena = cc->arena;
    TapeStream* const s = (TapeStream*)tape_arena_span(arena, sizeof(TapeStream));
    bool ok = s != NULL;
    if (ok)
    {
        s->kinds = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_ENTRIES);
        s->classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_ENTRIES);
        s->values = (uint64_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_ENTRIES * 8u);
        s->local_classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_LOCALS);
        s->local_flags = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_LOCALS);
        s->call_targets = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_CALLS * 4u);
        s->call_first = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_CALLS * 4u);
        s->call_argument_counts = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_CALLS * 4u);
        s->call_variadic = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_CALLS);
        s->call_result_classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_CALLS);
        s->argument_classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_ARGUMENTS);
        s->argument_scratch = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_ARGUMENTS);
        s->functions = (CTapeStreamFunction*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_FUNCTIONS * sizeof(CTapeStreamFunction));
        s->label_entries = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_LABELS_MAX * 4u);
        s->label_chains = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_LABELS_MAX * 4u);
        s->case_entries = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_CASES_MAX * 4u);
        ok = s->label_entries != NULL && s->label_chains != NULL && s->case_entries != NULL && s->kinds != NULL && s->classes != NULL && s->values != NULL && s->local_classes != NULL && s->local_flags != NULL && s->call_targets != NULL && s->call_first != NULL &&
             s->call_argument_counts != NULL && s->call_variadic != NULL && s->call_result_classes != NULL && s->argument_classes != NULL && s->argument_scratch != NULL && s->functions != NULL;
    }
    if (ok)
    {
        cc->compiled->stream = s;
    }
    else
    {
        tape_cc_bail(cc, "the stream's columns don't fit the reservation");
    }
    return ok;
}

// An attribute's name, about to be read (the generator's position is at it). returns_twice, which the generator
// ignores, marks its function's callers (Tier0Function.calls_returns_twice): until the hand-over carries the
// attribute with its symbol, no function after it that calls anything is taken.
static void tape_stream_attribute(TapeCC* cc)
{
    static const char plain[] = "returns_twice";
    static const char wrapped[] = "__returns_twice__";
    if (tape_cc_peek(cc, 0) == TAPE_IDENT)
    {
        const uint32_t ident = cc->data[cc->pos];
        const char* const text = tape_ident_text(cc->tape->names, ident);
        const uint32_t length = tape_ident_length(cc->tape->names, ident);
        const bool twice = (length == sizeof(plain) - 1u && memcmp(text, plain, length) == 0) || (length == sizeof(wrapped) - 1u && memcmp(text, wrapped, length) == 0);
        if (twice && (cc->compiled->stream != NULL || tape_stream_open(cc)))
        {
            cc->compiled->stream->twice_declared = true;
        }
    }
}

// Whether the reader gives a direct call of function `sym` a form of its own (CTapeStreamReader.lowered_call), by its
// name as the source spells it.
static bool tape_stream_lowered_call(const TapeCC* cc, uint32_t sym)
{
    const TapeObjSym* const symbol = cc->compiled->syms + sym;
    const CTapeStreamReader* const reader = tape_stream_reader;
    return reader != NULL && reader->lowered_call != NULL && symbol->ident != 0 &&
           reader->lowered_call(reader->context, (const uint8_t*)tape_ident_text(cc->tape->names, symbol->ident), tape_ident_length(cc->tape->names, symbol->ident));
}

// A function's start: its columns begin where the unit's end, and its result's class is known.
static void tape_stream_function_begin(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    (void)sym;
    (void)name;
    if (cc->compiled->stream != NULL || tape_stream_open(cc))
    {
        TapeStream* const s = cc->compiled->stream;
        const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t result = tape_stream_class(cc, function->inner);
        s->refusal = NULL;
        s->live = true;
        s->inside = true;
        s->jumped = false;
        s->pending_always = false;
        s->statement = 0;
        s->statement_top = s->count;
        s->pending_exits = 0;
        s->pending_count = 0;
        s->run_count = 0;
        s->owner_count = 0;
        s->comma_count = 0;
        memset(s->label_entries, 0, (size_t)s->label_count * 4u);
        memset(s->label_chains, 0, (size_t)s->label_count * 4u);
        s->label_count = 0;
        s->result_class = (uint8_t)result;
        s->entry_base = s->count;
        s->local_base = s->local_count;
        s->call_base = s->call_count;
        s->argument_base = s->argument_count;
        s->scratch_count = 0;
        s->parameter_count = 0;
        s->declared = 0;
        s->declared_base = 0;
        s->insert_count = 0;
        while (s->high != 0)
        {
            s->slots[s->high].state = TAPE_STREAM_LAZY;
            s->high -= 1u;
        }
        if (result != BUSTER_C_TAPE_TYPED_CLASS_VOID && !tape_stream_class_scalar(result))
        {
            tape_stream_refuse(cc, "a result of a class the sink doesn't write");
        }
        else if ((function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0 || ((function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 && function->count != 0))
        {
            // (`int main()` has no parameters, and is taken.)
            tape_stream_refuse(cc, "a variadic function's definition, or one with an identifier list");
        }
        else if (cc->function_noreturn || cc->function_target != 0)
        {
            tape_stream_refuse(cc, "a noreturn function, or one with a target attribute");
        }
        else if (s->function_count >= BUSTER_TAPE_STREAM_FUNCTIONS)
        {
            tape_stream_refuse(cc, "more functions than the sink records");
        }
    }
}

// A qualifier or `static` in an array's brackets, about to be passed. The generator keeps a const alone
// (TapeDeclaratorFrame.bracket_const): `int x[volatile 5]` is a parameter it doesn't know as volatile, whose every read
// the lowering writes as a load through its address. Until a function ends, an array parameter after one is refused
// (tape_stream_parameter): the function's own, or that of a prototype before it.
static void tape_stream_bracket(TapeCC* cc, uint32_t qualifier)
{
    if (qualifier == TAPE_KW_VOLATILE && (cc->compiled->stream != NULL || tape_stream_open(cc)))
    {
        cc->compiled->stream->bracket_volatile = true;
    }
}

// A local's class recorded and its number put in its binding. False where the function was refused.
static bool tape_stream_bind(TapeCC* cc, TapeStream* s, TapeValue* binding)
{
    const uint32_t cls = tape_stream_class(cc, binding->type);
    const uint32_t local = s->local_count - s->local_base;
    bool bound = false;
    if (!tape_stream_class_scalar(cls))
    {
        tape_stream_refuse(cc, "a local or a parameter that isn't an integer or a pointer");
    }
    else if ((tape_cc_own_qualifiers(binding->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
    {
        tape_stream_refuse(cc, "a volatile object");
    }
    else if (binding->kind != TAPE_VALUE_LOCAL || s->local_count >= BUSTER_TAPE_STREAM_LOCALS || local >= BUSTER_TAPE_STREAM_FUNCTION_LOCALS)
    {
        tape_stream_refuse(cc, "a local the sink can't number");
    }
    else
    {
        s->local_classes[s->local_count] = (uint8_t)cls;
        s->local_flags[s->local_count] = 0;
        s->local_count += 1u;
        binding->sym |= (local + 1u) << BUSTER_TAPE_STREAM_LOCAL_SHIFT;
        bound = true;
    }
    return bound;
}

// A parameter: the function's first locals, in the signature's order.
static void tape_stream_parameter(TapeCC* cc, uint32_t index, TapeValue* binding)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        if (index != s->local_count - s->local_base)
        {
            tape_stream_refuse(cc, "a parameter out of its order");
        }
        else if (s->bracket_volatile && (index >= 32u || ((cc->array_params >> index) & 1u) != 0))
        {
            tape_stream_refuse(cc, "an array parameter after a volatile in an array's brackets");
        }
        else if (tape_stream_bind(cc, s, binding))
        {
            s->parameter_count += 1u;
        }
    }
}

// An automatic local's declaration: the next local, in the order the declarations come.
static void tape_stream_local(TapeCC* cc, TapeValue* binding)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        s->declared = s->local_count - s->local_base;
        s->declared_base = binding->disp;
        (void)tape_stream_bind(cc, s, binding);
    }
}

// The generator's label for the name at token `ahead` of the current one, numbered as it numbers them; UINT32_MAX where
// it has no room for one (and has left the path).
static uint32_t tape_stream_label(TapeCC* cc, TapeStream* s, uint32_t ahead)
{
    const TapeLabel* const label = tape_cc_label(cc, cc->data[cc->pos + ahead]);
    uint32_t result = UINT32_MAX;
    if (cc->bail == NULL)
    {
        result = (uint32_t)(label - cc->labels);
        s->label_count = result >= s->label_count ? result + 1u : s->label_count;
    }
    return result;
}

// The control a break (a loop or a switch) or a continue (a loop) leaves, as the generator finds it
// (tape_cc_control_find); UINT32_MAX for one outside any, which the generator refuses.
static uint32_t tape_stream_leaves(const TapeCC* cc, bool is_continue)
{
    uint32_t found = UINT32_MAX;
    for (uint32_t i = cc->control_count; i != 0 && found == UINT32_MAX; i -= 1)
    {
        const uint32_t kind = cc->controls[i - 1u].kind;
        if (kind == TAPE_CONTROL_WHILE || kind == TAPE_CONTROL_DO || kind == TAPE_CONTROL_FOR || (!is_continue && kind == TAPE_CONTROL_SWITCH))
        {
            found = i - 1u;
        }
        else if (kind == TAPE_CONTROL_FUNCTION)
        {
            i = 1;
        }
    }
    return found;
}

// A break's or a continue's JUMP: to the loop's top where it is known (a while's continue), else chained on the
// control's row until its end, or its condition, is written. One after a jump is a statement the lowering drops: it
// writes nothing, but a break still counts as its loop's (the lowering looks for one in the source).
static void tape_stream_leave(TapeCC* cc, TapeStream* s, bool is_continue)
{
    const uint32_t found = tape_stream_leaves(cc, is_continue);
    if (found != UINT32_MAX && s->jumped)
    {
        s->controls[found].broken |= !is_continue;
    }
    else if (found != UINT32_MAX)
    {
        TapeStreamControl* const row = s->controls + found;
        if (!is_continue)
        {
            tape_stream_jump(cc, s, BUSTER_C_TAPE_TYPED_JUMP, BUSTER_C_TAPE_TYPED_CLASS_VOID, &row->exits);
            row->broken = true;
        }
        else if (cc->controls[found].kind == TAPE_CONTROL_WHILE)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_JUMP, BUSTER_C_TAPE_TYPED_CLASS_VOID, row->top - s->entry_base);
        }
        else
        {
            tape_stream_jump(cc, s, BUSTER_C_TAPE_TYPED_JUMP, BUSTER_C_TAPE_TYPED_CLASS_VOID, &row->continues);
        }
        s->jumped = true;
    }
}

// A statement's start. A jump statement is its JUMP; a label is where its jumps arrive; an if's and a loop's entries
// come with their conditions and their ends (tape_stream_condition, tape_stream_close). A statement after a jump is one
// the lowering leaves out, as clang does: the function is the lowering's then, and so is one where the generator's
// reachability (clang's, for its warnings) and the lowering's rule differ.
static void tape_stream_statement(TapeCC* cc, uint32_t kind)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const bool label = kind == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_COLON;
        const bool is_case = kind == TAPE_KW_CASE || kind == TAPE_KW_DEFAULT;
        // What the lowering drops after a jump: every statement but one a jump can reach (a label's, a case's). The
        // sink writes none of them: a block's braces and an empty statement have no entries, and a jump statement's
        // JUMP is left out (tape_stream_leave); any other statement there is the lowering's.
        const bool silent = kind == TAPE_RBRACE || kind == TAPE_LBRACE || kind == TAPE_SEMI || kind == TAPE_KW_BREAK || kind == TAPE_KW_CONTINUE ||
                            (kind == TAPE_KW_GOTO && tape_cc_peek(cc, 1) == TAPE_IDENT) || (kind == TAPE_KW_RETURN && tape_cc_peek(cc, 1) == TAPE_SEMI);
        if (s->high != 0 || s->pending_count != 0)
        {
            tape_stream_refuse(cc, "a value left over a statement's end");
        }
        else if (s->jumped && !silent && !label && !is_case)
        {
            tape_stream_refuse(cc, "a statement after a jump");
        }
        else
        {
            s->statement = kind;
            s->statement_top = s->count;
            switch (kind)
            {
                case TAPE_KW_CASE:
                case TAPE_KW_DEFAULT:
                {
                    // A case's entry, kept by the generator's number for it (it reads the value next); a default's
                    // on its switch's row.
                    uint32_t found = UINT32_MAX;
                    for (uint32_t i = cc->control_count; i != 0 && found == UINT32_MAX; i -= 1)
                    {
                        if (cc->controls[i - 1u].kind == TAPE_CONTROL_SWITCH)
                        {
                            found = i - 1u;
                        }
                        else if (cc->controls[i - 1u].kind == TAPE_CONTROL_FUNCTION)
                        {
                            i = 1;
                        }
                    }
                    if (found == UINT32_MAX || cc->case_count >= BUSTER_TAPE_CASES_MAX)
                    {
                        // (The generator's to refuse.)
                    }
                    else if (kind == TAPE_KW_DEFAULT)
                    {
                        s->controls[found].fallback = s->count + 1u;
                        s->jumped = false;
                    }
                    else
                    {
                        s->case_entries[cc->case_count] = s->count;
                        s->jumped = false;
                    }
                    break;
                }
                case TAPE_KW_ASM:
                case TAPE_KW_ATTRIBUTE:
                case TAPE_PRAGMA_LOOP:
                    tape_stream_refuse(cc, "an asm statement, a statement's attribute or a loop pragma");
                    break;
                case TAPE_KW_BREAK:
                case TAPE_KW_CONTINUE:
                    tape_stream_leave(cc, s, kind == TAPE_KW_CONTINUE);
                    break;
                case TAPE_KW_GOTO:
                    if (tape_cc_peek(cc, 1) != TAPE_IDENT)
                    {
                        tape_stream_refuse(cc, "a computed goto");
                    }
                    else if (!s->jumped)
                    {
                        const uint32_t target = tape_stream_label(cc, s, 1);
                        if (target == UINT32_MAX)
                        {
                        }
                        else if (s->label_entries[target] != 0)
                        {
                            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_JUMP, BUSTER_C_TAPE_TYPED_CLASS_VOID, s->label_entries[target] - 1u - s->entry_base);
                        }
                        else
                        {
                            tape_stream_jump(cc, s, BUSTER_C_TAPE_TYPED_JUMP, BUSTER_C_TAPE_TYPED_CLASS_VOID, &s->label_chains[target]);
                        }
                        s->jumped = true;
                    }
                    break;
                case TAPE_IDENT:
                    if (label)
                    {
                        const uint32_t target = tape_stream_label(cc, s, 0);
                        if (target != UINT32_MAX && s->label_entries[target] == 0)
                        {
                            s->label_entries[target] = s->count + 1u;
                            tape_stream_patch(s, s->label_chains[target], s->count);
                            s->label_chains[target] = 0;
                            s->jumped = false;
                        }
                    }
                    break;
                case TAPE_KW_RETURN:
                    if (tape_cc_peek(cc, 1) == TAPE_SEMI && !s->jumped)
                    {
                        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_RETURN, BUSTER_C_TAPE_TYPED_CLASS_VOID, 0);
                        s->jumped = true;
                    }
                    break;
                default:
                    break;
            }
        }
    }
}

// A new owner of hidden locals, whose entries start at `start`: its first local as an entry's value (its second's is
// that plus one; `second` VOID: it has one). tape_stream_function_end gives them their numbers.
static uint64_t tape_stream_owner(TapeCC* cc, TapeStream* s, uint32_t start, uint32_t first, uint32_t second)
{
    const uint32_t owner = s->owner_count;
    uint64_t value = BUSTER_TAPE_STREAM_HIDDEN_LOCAL;
    if (owner >= BUSTER_TAPE_STREAM_OWNERS)
    {
        tape_stream_refuse(cc, "more switches and postfix operators through addresses than the sink keeps");
    }
    else
    {
        s->owner_starts[owner] = start;
        s->owner_classes[owner][0] = (uint8_t)first;
        s->owner_classes[owner][1] = (uint8_t)second;
        s->owner_count = owner + 1u;
        value |= (uint64_t)owner << 1;
    }
    return value;
}

// A switch's start, its value on top: the value at its promoted class, set to a local of the switch's own (which the
// lowering numbers after the function's declared locals: tape_stream_function_end gives it its number). The dispatch
// that reads the local goes here, once the body's cases are known (tape_stream_switch_end); the body is reached at its
// cases alone.
static void tape_stream_switch(TapeCC* cc, TapeStream* s, TapeStreamControl* row)
{
    tape_stream_settle(cc, s);
    const uint32_t top = (uint32_t)(cc->vtop - cc->values);
    const TapeStreamSlot* const slot = s->slots + top;
    const uint32_t own = top == 0 ? (uint32_t)BUSTER_TAPE_STREAM_NO_CLASS : tape_stream_own(cc, s, top);
    const uint32_t tc = tape_cc_class(cc, cc->vtop->type);
    if (top != 1u || !tape_stream_class_scalar(own) || tc == TAPE_CLASS_PTR || tc == TAPE_CLASS_ARRAY)
    {
        tape_stream_refuse(cc, "a switch on something that isn't its statement's one integer");
    }
    else if (tape_class_in(tc, BUSTER_TAPE_CLASSES_WIDE128))
    {
        // The lowering's compare chain holds one CONST per case, which a 128-bit value doesn't fit.
        tape_stream_refuse(cc, "a switch on a 128-bit integer");
    }
    else if (slot->state == TAPE_STREAM_LAZY && cc->vtop->kind == TAPE_VALUE_IMM)
    {
        // The lowering folds it: the entries of the case the constant selects alone.
        tape_stream_refuse(cc, "a switch on a constant");
    }
    else
    {
        const uint32_t cls = tape_stream_promote(own);
        if (tape_stream_operand(cc, s, top, cls) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            const uint64_t local = tape_stream_owner(cc, s, slot->start, cls, BUSTER_C_TAPE_TYPED_CLASS_VOID);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SET_LOCAL, cls, local);
            row->top = s->count;
            row->local = (uint32_t)local;
            row->cls = (uint8_t)cls;
            s->jumped = true;
        }
    }
    if (top != 0)
    {
        tape_stream_pop(s, top);
    }
}

// Whether the lowering gives a switch a jump table (check_lower_switch_table, LLVM's rule at -O0): four cases or more
// in four clusters or more (runs of consecutive values that go to one label), over a range of at most 65,536 values of
// which the cases are a tenth or more.
static inline bool tape_stream_switch_table(uint32_t count, uint32_t clusters, uint64_t range)
{
    return count >= 4u && clusters >= 4u && range <= (UINT64_C(1) << 16) && (uint64_t)count * 100u >= range * 10u;
}

// A switch's end: its dispatch, put in at its body's start (jumps to the body's first entry go past it). The lowering's
// compare chain: for each case in the source's order, the value's local compared with the case's constant and a branch
// to the case's entry; then a JUMP to the default's entry, or past the body. A switch the lowering dispatches another
// way is the lowering's: a jump table's labels are symbols the hand-over doesn't carry yet, and 128 cases or more
// without a table are a tree.
static void tape_stream_switch_end(TapeCC* cc, TapeStream* s, const TapeControl* control, TapeStreamControl* row)
{
    const uint32_t first = control->b;
    const uint32_t count = cc->case_count - first;
    const TapeCase* const cases = cc->cases + first;
    const uint32_t cls = row->cls;
    const bool wide = cls == BUSTER_C_TAPE_TYPED_CLASS_I64 || cls == BUSTER_C_TAPE_TYPED_CLASS_U64;
    const uint64_t mask = wide ? UINT64_MAX : (uint64_t)UINT32_MAX;
    const uint64_t sign = cls == BUSTER_C_TAPE_TYPED_CLASS_I32 ? UINT64_C(1) << 31 : (cls == BUSTER_C_TAPE_TYPED_CLASS_I64 ? UINT64_C(1) << 63 : 0u);
    if (count >= 128u)
    {
        tape_stream_refuse(cc, "a switch of 128 cases or more");
    }
    else
    {
        // The cases by value, in the class's unsigned order: their range and their clusters. Cases with one entry
        // share the lowering's label, an empty statement between them or not.
        uint64_t keys[128];
        uint8_t order[128];
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint64_t key = ((uint64_t)cases[i].value & mask) ^ sign;
            uint32_t at = i;
            while (at != 0 && keys[at - 1u] > key)
            {
                keys[at] = keys[at - 1u];
                order[at] = order[at - 1u];
                at -= 1u;
            }
            keys[at] = key;
            order[at] = (uint8_t)i;
        }
        uint32_t clusters = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            clusters += (uint32_t)!(i != 0 && keys[i] == keys[i - 1u] + 1u && s->case_entries[first + order[i]] == s->case_entries[first + order[i - 1u]]);
        }
        const uint64_t range = count != 0 ? keys[count - 1u] - keys[0] + 1u : 0u;
        if (tape_stream_switch_table(count, clusters, range))
        {
            tape_stream_refuse(cc, "a switch the lowering dispatches through a jump table");
        }
        else
        {
            for (uint32_t i = 0; i < count; i += 1)
            {
                tape_stream_insert(cc, s, row->top, BUSTER_C_TAPE_TYPED_LOCAL, cls, BUSTER_TAPE_STREAM_HIDDEN_LOCAL | row->local, true);
                tape_stream_insert(cc, s, row->top, BUSTER_C_TAPE_TYPED_CONST, cls, tape_stream_constant(cls, cases[i].value), true);
                tape_stream_insert(cc, s, row->top, BUSTER_C_TAPE_TYPED_EQ, BUSTER_C_TAPE_TYPED_CLASS_I32, 0, true);
                tape_stream_insert(cc, s, row->top, BUSTER_C_TAPE_TYPED_BRANCH_TRUE, BUSTER_C_TAPE_TYPED_CLASS_I32, s->case_entries[first + i] - s->entry_base, true);
            }
            const uint32_t fallback = row->fallback != 0 ? row->fallback - 1u : s->count;
            tape_stream_insert(cc, s, row->top, BUSTER_C_TAPE_TYPED_JUMP, BUSTER_C_TAPE_TYPED_CLASS_VOID, fallback - s->entry_base, true);
        }
    }
}

// A control pushed: its row. An if's and a while's conditions were read before it: their branches wait for it.
static void tape_stream_control(TapeCC* cc, const TapeControl* control)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        TapeStreamControl* const row = s->controls + (control - cc->controls);
        *row = (TapeStreamControl){ 0 };
        switch (control->kind)
        {
            case TAPE_CONTROL_IF:
                row->exits = s->pending_exits;
                break;
            case TAPE_CONTROL_WHILE:
                row->top = s->statement_top;
                row->exits = s->pending_exits;
                row->always = s->pending_always;
                break;
            case TAPE_CONTROL_DO:
                row->top = s->count;
                break;
            case TAPE_CONTROL_FOR:
                // (Until its condition is read: one without a condition loops for ever.)
                row->always = true;
                break;
            case TAPE_CONTROL_SWITCH:
                tape_stream_switch(cc, s, row);
                break;
            default:
                break;
        }
        s->pending_exits = 0;
        s->pending_always = false;
    }
}

// A for statement's top, after its first clause: where its end jumps back to.
static void tape_stream_top(TapeCC* cc, const TapeControl* control)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        s->controls[control - cc->controls].top = s->count;
    }
}

// A statement's condition, read and not yet a truth of the generator's: an if's and a while's (`control` NULL: their
// control is pushed next) and a for's branch where it is false, past the body; a do's branches back to its top where it
// is true. A loop's constant condition is written as the lowering writes it, a CONST and the branch; an if's is folded
// there, and is the lowering's.
static void tape_stream_condition(TapeCC* cc, const TapeControl* control)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        const TapeValue* const v = cc->vtop;
        const bool is_do = control != NULL && control->kind == TAPE_CONTROL_DO;
        const bool constant = top != 0 && s->slots[top].state == TAPE_STREAM_LAZY && v->kind == TAPE_VALUE_IMM;
        uint32_t chain = 0;
        bool always = false;
        if (top != 1u)
        {
            tape_stream_refuse(cc, "a condition that isn't its statement's one value");
        }
        else if (constant)
        {
            if ((control == NULL && s->statement == TAPE_KW_IF) || !tape_class_in(tape_cc_class(cc, v->type), BUSTER_TAPE_CLASSES_INTEGER))
            {
                tape_stream_refuse(cc, "a constant condition");
            }
            else
            {
                // (The constant's truth, an int.)
                always = v->imm != 0;
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I32, always);
                tape_stream_jump(cc, s, is_do ? BUSTER_C_TAPE_TYPED_BRANCH_TRUE : BUSTER_C_TAPE_TYPED_BRANCH_FALSE, BUSTER_C_TAPE_TYPED_CLASS_I32, &chain);
            }
        }
        else
        {
            (void)tape_stream_branch(cc, s, top, is_do, &chain, true);
        }
        if (s->live)
        {
            if (control == NULL)
            {
                s->pending_exits = chain;
                s->pending_always = always;
            }
            else
            {
                TapeStreamControl* const row = s->controls + (control - cc->controls);
                if (is_do)
                {
                    tape_stream_patch(s, chain, row->top);
                }
                else
                {
                    // (A for with a condition, even the constant 1, is no loop for ever to the lowering's rule.)
                    row->exits = chain;
                    row->always = false;
                }
            }
        }
        if (top != 0)
        {
            tape_stream_pop(s, top);
        }
    }
}

// An if's else: a JUMP over it ends the first branch (after a return too, as the lowering has it), and the condition's
// branches arrive.
static void tape_stream_else(TapeCC* cc)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        TapeStreamControl* const row = s->controls + cc->control_count - 1u;
        uint32_t over = 0;
        tape_stream_jump(cc, s, BUSTER_C_TAPE_TYPED_JUMP, BUSTER_C_TAPE_TYPED_CLASS_VOID, &over);
        tape_stream_patch(s, row->exits, s->count);
        row->exits = over;
        row->jumped = s->jumped;
        s->jumped = false;
    }
}

// Where a do's and a for's continues go: the do's condition, the for's third expression, about to be written.
static void tape_stream_continue(TapeCC* cc)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        TapeStreamControl* const row = s->controls + cc->control_count - 1u;
        tape_stream_patch(s, row->continues, s->count);
        row->continues = 0;
        s->jumped = false;
    }
}

// A control's end (the generator's top one): a loop's JUMP back, a switch's dispatch, and the arrival of what leaves
// it. Whether a path goes on is the lowering's rule: always after an if without an else, after a do and after a switch;
// after an else, unless neither branch goes on; after a while or a for, unless it loops for ever and no break leaves it.
static void tape_stream_close(TapeCC* cc)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        const uint32_t index = cc->control_count - 1u;
        TapeStreamControl* const row = s->controls + index;
        switch (cc->controls[index].kind)
        {
            case TAPE_CONTROL_IF:
            case TAPE_CONTROL_DO:
                tape_stream_patch(s, row->exits, s->count);
                s->jumped = false;
                break;
            case TAPE_CONTROL_ELSE:
                tape_stream_patch(s, row->exits, s->count);
                s->jumped = s->jumped && row->jumped;
                break;
            case TAPE_CONTROL_WHILE:
            case TAPE_CONTROL_FOR:
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_JUMP, BUSTER_C_TAPE_TYPED_CLASS_VOID, row->top - s->entry_base);
                tape_stream_patch(s, row->exits, s->count);
                s->jumped = row->always && !row->broken;
                break;
            case TAPE_CONTROL_SWITCH:
                tape_stream_switch_end(cc, s, cc->controls + index, row);
                tape_stream_patch(s, row->exits, s->count);
                s->jumped = false;
                break;
            default:
                break;
        }
    }
}

// What the object on top is as the target of an assignment, `++` or `--`, whose class is `cls`: a scalar local or
// global named directly (PLACE_LOCAL, PLACE_GLOBAL; `*row` its number or its symbol), or an object reached through an
// address (PLACE_MEMORY), which is written here where it is an address constant's, folded. LAZY where the sink doesn't
// follow the object (and has refused).
static uint32_t tape_stream_target_place(TapeCC* cc, TapeStream* s, uint32_t top, uint32_t cls, uint32_t* row)
{
    TapeStreamSlot* const slot = s->slots + top;
    const TapeValue* const place = cc->values + top;
    const uint32_t local = slot->state == TAPE_STREAM_LAZY && place->kind == TAPE_VALUE_LOCAL ? place->sym >> BUSTER_TAPE_STREAM_LOCAL_SHIFT : 0u;
    const uint32_t global = slot->state == TAPE_STREAM_LAZY && local == 0 ? tape_stream_global(cc, place) : 0u;
    uint32_t target = TAPE_STREAM_LAZY;
    if (local != 0)
    {
        if (local - 1u >= s->local_count - s->local_base || s->local_classes[s->local_base + local - 1u] != cls)
        {
            tape_stream_refuse(cc, "a local read as another class than its own");
        }
        else
        {
            target = TAPE_STREAM_PLACE_LOCAL;
            *row = local - 1u;
        }
    }
    else if (global != 0)
    {
        target = TAPE_STREAM_PLACE_GLOBAL;
        *row = global;
    }
    else if (slot->state == TAPE_STREAM_MEMORY)
    {
        target = TAPE_STREAM_PLACE_MEMORY;
    }
    else if (slot->state == TAPE_STREAM_DESIGNATOR)
    {
        const uint32_t symbol = slot->row;
        const int64_t offset = tape_stream_total(slot);
        tape_stream_flush_below(cc, s, top);
        slot->start = s->count;
        tape_stream_address_entries(cc, s, symbol, offset);
        tape_stream_mark(s, top, TAPE_STREAM_MEMORY, BUSTER_TAPE_STREAM_NO_CLASS);
        target = TAPE_STREAM_PLACE_MEMORY;
    }
    else
    {
        tape_stream_refuse(cc, "an assignment to, or an increment of, something the sink doesn't follow");
    }
    return target;
}

// A target's store: one that leaves the value (an assignment's, a prefix operator's), or one that leaves nothing (a
// postfix operator's, whose value is the old one).
static void tape_stream_store(TapeCC* cc, TapeStream* s, uint32_t target, uint32_t cls, uint32_t row, bool leaves)
{
    if (target == TAPE_STREAM_PLACE_LOCAL)
    {
        tape_stream_entry(cc, s, leaves ? BUSTER_C_TAPE_TYPED_STORE_LOCAL : BUSTER_C_TAPE_TYPED_SET_LOCAL, cls, row);
    }
    else if (target == TAPE_STREAM_PLACE_GLOBAL)
    {
        tape_stream_entry(cc, s, leaves ? BUSTER_C_TAPE_TYPED_STORE_GLOBAL : BUSTER_C_TAPE_TYPED_SET_GLOBAL, cls, row);
    }
    else
    {
        tape_stream_entry(cc, s, leaves ? BUSTER_C_TAPE_TYPED_STORE : BUSTER_C_TAPE_TYPED_SET, cls, 0);
    }
}

// An assignment's operator arrives, its target on top: marked, so that no entry reads it as a value. For `=` a target
// named directly is the store's own operand, and any other's address is written now, before the value's entries. A
// compound assignment also reads the old value now, as the lowering does before the right operand: a LOCAL or a GLOBAL,
// or DUP and LOAD after the address.
static void tape_stream_assign_open(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t top)
{
    TapeStreamSlot* const slot = s->slots + top;
    const uint32_t type = cc->vtop->type;
    const uint32_t tc = tape_cc_class(cc, type);
    const uint32_t cls = tape_stream_classes[tc];
    const bool compound = token != TAPE_ASSIGN;
    const uint32_t binary = compound ? token - TAPE_STAR_ASSIGN + TAPE_STAR : (uint32_t)TAPE_PLUS;
    if (top == 0 || !tape_stream_class_scalar(cls) || (tape_cc_own_qualifiers(type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
    {
        tape_stream_refuse(cc, "an assignment to an object of a class the sink doesn't write");
    }
    else if (compound && (binary >= TAPE_KIND_COUNT || tape_stream_binary_kinds[binary] == 0 || (tc == TAPE_CLASS_PTR && binary != TAPE_PLUS && binary != TAPE_MINUS)))
    {
        tape_stream_refuse(cc, "a compound assignment the sink doesn't write");
    }
    else
    {
        uint32_t row = 0;
        const uint32_t target = tape_stream_target_place(cc, s, top, cls, &row);
        if (target == TAPE_STREAM_PLACE_MEMORY && compound)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, BUSTER_C_TAPE_TYPED_CLASS_U64, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOAD, cls, 0);
        }
        else if (target != TAPE_STREAM_LAZY && compound)
        {
            tape_stream_flush_below(cc, s, top);
            slot->start = s->count;
            tape_stream_entry(cc, s, target == TAPE_STREAM_PLACE_LOCAL ? BUSTER_C_TAPE_TYPED_LOCAL : BUSTER_C_TAPE_TYPED_GLOBAL, cls, row);
        }
        if (target != TAPE_STREAM_LAZY)
        {
            tape_stream_mark(s, top, compound ? (uint32_t)TAPE_STREAM_UPDATE : target, cls);
            slot->row = row;
            slot->target = (uint8_t)target;
            slot->jump = s->count;
        }
    }
}

// An operator pushed. An assignment's target and a call's function are the generator's top value then: marked, so that
// no entry reads them as values. A call's row is numbered here, where the call opens. An operator this slice doesn't
// write refuses the function.
static void tape_stream_operator(TapeCC* cc, const TapeOp* op)
{
    // (The frame's number first: a comma's frame that this one replaced has closed.)
    TapeStream* const open = cc->compiled->stream;
    if (open != NULL)
    {
        open->frame_serial += 1u;
        open->frame_ids[op - cc->ops] = open->frame_serial;
    }
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        switch (op->kind)
        {
            case TAPE_OP_BASE:
            case TAPE_OP_PAREN:
            case TAPE_OP_CAST:
            case TAPE_OP_ANDAND:
            case TAPE_OP_OROR:
            case TAPE_OP_TERNARY:
            case TAPE_OP_INDEX:
                // (A logical operator's and a conditional's first operand was read where it arrived:
                // tape_stream_logical, tape_stream_question. A subscript is written where it closes: tape_stream_index.)
                break;
            case TAPE_OP_BINARY:
                if (tape_stream_binary_kinds[op->token] == 0)
                {
                    tape_stream_refuse(cc, "an operator the sink doesn't write");
                }
                break;
            case TAPE_OP_UNARY:
                if (op->token != TAPE_MINUS && op->token != TAPE_TILDE && op->token != TAPE_BANG && op->token != TAPE_PLUS && op->token != TAPE_STAR && op->token != TAPE_AMP &&
                    op->token != TAPE_INC && op->token != TAPE_DEC)
                {
                    tape_stream_refuse(cc, "an operator the sink doesn't write");
                }
                break;
            case TAPE_OP_ASSIGN:
                tape_stream_assign_open(cc, s, op->token, top);
                break;
            case TAPE_OP_CALL:
            {
                const uint32_t index = op->a;
                const TapeValue* const callee = cc->values + index;
                if (index == 0 || index > top || s->slots[index].state != TAPE_STREAM_LAZY || callee->kind != TAPE_VALUE_GLOBAL || callee->disp != 0 ||
                    tape_cc_class(cc, callee->type) != TAPE_CLASS_FUNCTION)
                {
                    tape_stream_refuse(cc, "a call that isn't a direct call of a function");
                }
                else if (s->call_count >= BUSTER_TAPE_STREAM_CALLS)
                {
                    tape_stream_refuse(cc, "the unit's stream is full");
                }
                else if (s->twice_declared)
                {
                    tape_stream_refuse(cc, "a call in a unit that declares a returns_twice function");
                }
                else if (tape_stream_lowered_call(cc, callee->sym))
                {
                    tape_stream_refuse(cc, "a call of a library function the lowering gives a form of its own");
                }
                else
                {
                    tape_stream_mark(s, index, TAPE_STREAM_CALLEE, BUSTER_TAPE_STREAM_NO_CLASS);
                    s->slots[index].row = s->call_count - s->call_base;
                    s->call_argument_counts[s->call_count] = UINT32_MAX;
                    s->call_count += 1u;
                }
                break;
            }
            default:
                tape_stream_refuse(cc, "an operator the sink doesn't write");
                break;
        }
    }
}

// A division or a remainder by a positive power of two, the lowering's normal forms: an unsigned one's shift or mask,
// a signed one's with the sign's bias added first. The dividend's entries are written; the divisor is `value`.
static void tape_stream_divide(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t cls, uint64_t value)
{
    const uint32_t shift = (uint32_t)__builtin_ctzll(value);
    const uint64_t sign = cls == BUSTER_C_TAPE_TYPED_CLASS_I64 ? 63u : 31u;
    const bool biased = tape_stream_class_signed(cls) && shift != 0;
    if (token == TAPE_SLASH)
    {
        if (biased)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, cls, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, sign);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SHR, cls, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, value - 1u);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_AND, cls, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_ADD, cls, 0);
        }
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, shift);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SHR, cls, 0);
    }
    else if (biased)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, sign);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SHR, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, value - 1u);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_AND, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_ADD, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, tape_stream_constant(cls, -(int64_t)value));
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_AND, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SUB, cls, 0);
    }
    else
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, value - 1u);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_AND, cls, 0);
    }
}

// A pointer moved by an integer, the lowering's form and order: the pointer's value, the integer as a long (negated
// for a subtraction), and PTR_ADD with the size of what the pointer steps over. The pointer is at place `pointer`, the
// integer at `integer`, one of them the other's neighbour above. An integer written before its pointer (`i + p`, `i[p]`)
// is read after it where nothing of it is written yet, a variable or a constant; any other is the lowering's. The
// entries' start, or UINT32_MAX where the function was refused.
static uint32_t tape_stream_pointer_sum(TapeCC* cc, TapeStream* s, uint32_t pointer, uint32_t integer, uint32_t stride, bool negate)
{
    const uint32_t ti = tape_cc_class(cc, cc->values[integer].type);
    uint32_t start = UINT32_MAX;
    if (stride == 0)
    {
        tape_stream_refuse(cc, "arithmetic on a pointer to something without a size");
    }
    else if (!tape_class_in(ti, BUSTER_TAPE_CLASSES_INTEGER) || ti == TAPE_CLASS_BOOL)
    {
        tape_stream_refuse(cc, "a pointer moved by something that isn't an integer");
    }
    else if (pointer > integer && s->slots[integer].state != TAPE_STREAM_LAZY)
    {
        tape_stream_refuse(cc, "an integer before its pointer that isn't a variable or a constant");
    }
    else
    {
        tape_stream_flush_below(cc, s, pointer < integer ? pointer : integer);
        if (tape_stream_value(cc, s, pointer, BUSTER_C_TAPE_TYPED_CLASS_U64) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            const uint32_t first = s->slots[pointer].start;
            const uint32_t moved = pointer > integer ? tape_stream_leaf(cc, s, cc->values + integer, BUSTER_C_TAPE_TYPED_CLASS_I64)
                                                     : tape_stream_operand(cc, s, integer, BUSTER_C_TAPE_TYPED_CLASS_I64);
            if (moved != BUSTER_TAPE_STREAM_NO_CLASS)
            {
                if (negate)
                {
                    tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_NEG, BUSTER_C_TAPE_TYPED_CLASS_I64, 0);
                }
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_PTR_ADD, BUSTER_C_TAPE_TYPED_CLASS_U64, stride);
                start = s->live ? first : UINT32_MAX;
            }
        }
    }
    return start;
}

// `p + i`, `i + p` and `p - i`: an address constant moved by a constant is one still, of which nothing is written
// (the lowering folds it); any other is the sum's entries, a pointer's value.
static void tape_stream_pointer_move(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t top, bool left_pointer)
{
    const uint32_t left = top - 1u;
    const uint32_t pointer = left_pointer ? left : top;
    const uint32_t integer = left_pointer ? top : left;
    const TapeValue* const k = cc->values + integer;
    const uint32_t stride = tape_stream_stride(cc, cc->values[pointer].type);
    const bool constant = s->slots[integer].state == TAPE_STREAM_LAZY && k->kind == TAPE_VALUE_IMM && tape_class_in(tape_cc_class(cc, k->type), BUSTER_TAPE_CLASSES_INTEGER);
    uint32_t symbol = 0;
    int64_t offset = 0;
    if (constant && stride != 0 && tape_stream_static_pointer(cc, s, pointer, &symbol, &offset))
    {
        const int64_t moved = k->imm * (int64_t)stride;
        tape_stream_mark_address(s, left, symbol, token == TAPE_MINUS ? offset - moved : offset + moved);
    }
    else
    {
        const uint32_t start = tape_stream_pointer_sum(cc, s, pointer, integer, stride, token == TAPE_MINUS);
        if (start != UINT32_MAX)
        {
            tape_stream_mark(s, left, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_U64);
            s->slots[left].start = start;
        }
    }
}

// `p - q`: the two addresses' difference as a long, divided by the size of what they point to: a shift for a power of
// two, nothing for one byte. Two address constants' is the lowering's to fold.
static void tape_stream_pointer_difference(TapeCC* cc, TapeStream* s, uint32_t top)
{
    const uint32_t left = top - 1u;
    const uint32_t stride = tape_stream_stride(cc, cc->values[left].type);
    uint32_t symbol = 0;
    int64_t offset = 0;
    if (stride == 0)
    {
        tape_stream_refuse(cc, "arithmetic on a pointer to something without a size");
    }
    else if (tape_stream_static_pointer(cc, s, left, &symbol, &offset) && tape_stream_static_pointer(cc, s, top, &symbol, &offset))
    {
        tape_stream_refuse(cc, "two address constants subtracted or compared");
    }
    else if (tape_stream_operand(cc, s, left, BUSTER_C_TAPE_TYPED_CLASS_U64) != BUSTER_TAPE_STREAM_NO_CLASS && tape_stream_operand(cc, s, top, BUSTER_C_TAPE_TYPED_CLASS_U64) != BUSTER_TAPE_STREAM_NO_CLASS)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SUB, BUSTER_C_TAPE_TYPED_CLASS_U64, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, BUSTER_C_TAPE_TYPED_CLASS_I64, 0);
        if (stride > 1u && (stride & (stride - 1u)) == 0)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I64, (uint32_t)__builtin_ctz(stride));
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SHR, BUSTER_C_TAPE_TYPED_CLASS_I64, 0);
        }
        else if (stride > 1u)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I64, stride);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DIV, BUSTER_C_TAPE_TYPED_CLASS_I64, 0);
        }
        tape_stream_mark(s, left, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_I64);
    }
}

// A binary operator's reduction: both operands at the usual conversions' class (a shift's left one promoted and its
// count promoted alone; a comparison's result an int), then the operator's entry. Two constants are the generator's to
// fold: the folded one stays lazy. A pointer's arithmetic has its own forms (tape_stream_pointer_move,
// tape_stream_pointer_difference).
static void tape_stream_binary(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t top)
{
    const uint32_t left = top - 1u;
    const TapeValue* const a = cc->values + left;
    const TapeValue* const b = cc->values + top;
    const bool a_constant = s->slots[left].state == TAPE_STREAM_LAZY && a->kind == TAPE_VALUE_IMM;
    const bool b_constant = s->slots[top].state == TAPE_STREAM_LAZY && b->kind == TAPE_VALUE_IMM;
    const uint32_t ta = tape_cc_class(cc, a->type);
    const uint32_t tb = tape_cc_class(cc, b->type);
    const bool compare = token >= TAPE_LT && token <= TAPE_NE;
    const bool shift = token == TAPE_SHL || token == TAPE_SHR;
    const bool integers = tape_class_in(ta, BUSTER_TAPE_CLASSES_INTEGER) && tape_class_in(tb, BUSTER_TAPE_CLASSES_INTEGER) && ta != TAPE_CLASS_BOOL && tb != TAPE_CLASS_BOOL;
    // (An array is its address here: the generator decays it in its own reduction, which follows.)
    const bool ap = ta == TAPE_CLASS_PTR || ta == TAPE_CLASS_ARRAY;
    const bool bp = tb == TAPE_CLASS_PTR || tb == TAPE_CLASS_ARRAY;
    // Two pointers compared, or one with a null pointer constant: U64s.
    const bool pointers = compare && (ap || bp) && (ap || (a_constant && a->imm == 0 && tape_class_in(ta, BUSTER_TAPE_CLASSES_INTEGER))) &&
                          (bp || (b_constant && b->imm == 0 && tape_class_in(tb, BUSTER_TAPE_CLASSES_INTEGER)));
    uint32_t symbol = 0;
    int64_t offset = 0;
    if (a_constant && b_constant && integers)
    {
        // (Nothing to write: the generator leaves their value a constant.)
    }
    else if ((token == TAPE_PLUS && ap != bp) || (token == TAPE_MINUS && ap && !bp))
    {
        tape_stream_pointer_move(cc, s, token, top, ap);
    }
    else if (token == TAPE_MINUS && ap && bp)
    {
        tape_stream_pointer_difference(cc, s, top);
    }
    else if (pointers && tape_stream_static_pointer(cc, s, left, &symbol, &offset) && tape_stream_static_pointer(cc, s, top, &symbol, &offset))
    {
        // (The lowering may fold it.)
        tape_stream_refuse(cc, "two address constants subtracted or compared");
    }
    else if (!integers && !pointers)
    {
        tape_stream_refuse(cc, "an operator on operands that aren't integers");
    }
    else
    {
        const uint32_t pa = tape_class_promote(ta);
        const uint32_t pb = tape_class_promote(tb);
        const uint32_t cls = pointers ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_U64 : (shift ? pa : (pa > pb ? pa : pb));
        const uint32_t right = shift ? pb : cls;
        const uint32_t got = tape_stream_operand(cc, s, left, cls);
        const uint64_t divisor = b_constant ? tape_stream_constant(cls, b->imm) : 0u;
        const bool positive = tape_stream_class_signed(cls) ? (int64_t)divisor > 0 : divisor != 0;
        if (got == BUSTER_TAPE_STREAM_NO_CLASS)
        {
        }
        else if ((token == TAPE_SLASH || token == TAPE_PERCENT) && b_constant && positive && (divisor & (divisor - 1u)) == 0)
        {
            tape_stream_divide(cc, s, token, cls, divisor);
            tape_stream_mark(s, left, TAPE_STREAM_EMITTED, cls);
        }
        else if (tape_stream_operand(cc, s, top, right) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            const uint32_t result = compare ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_I32 : cls;
            tape_stream_entry(cc, s, tape_stream_binary_kinds[token], result, 0);
            tape_stream_mark(s, left, TAPE_STREAM_EMITTED, result);
        }
    }
    tape_stream_pop(s, top);
}

// One more operator of the truth at place `top`.
static void tape_stream_truth_push(TapeCC* cc, TapeStream* s, uint32_t kind, uint32_t chain, uint32_t nots, uint32_t test)
{
    if (s->run_count >= BUSTER_TAPE_STREAM_RUN - 1u)
    {
        // (A run is shorter than 255 operators: a count of its `!` fits TapeStreamTruth.nots.)
        tape_stream_refuse(cc, "more logical operators on one value than the sink keeps");
    }
    else
    {
        s->run[s->run_count] = (TapeStreamTruth){ .chain = chain, .test = test, .kind = (uint8_t)kind, .nots = (uint8_t)nots };
        s->run_count += 1u;
    }
}

// The value at place `top` starts a truth: written at its promoted class, its operators kept until its use says whether
// they are a value's entries or a condition's branches. False where the function was refused.
static bool tape_stream_truth_begin(TapeCC* cc, TapeStream* s, uint32_t top)
{
    TapeStreamSlot* const slot = s->slots + top;
    bool begun = slot->state == TAPE_STREAM_TRUTH;
    if (!begun)
    {
        const uint32_t own = tape_stream_own(cc, s, top);
        uint32_t symbol = 0;
        int64_t offset = 0;
        if (tape_stream_static_pointer(cc, s, top, &symbol, &offset))
        {
            tape_stream_refuse(cc, "an address constant as a truth");
        }
        else if (!tape_stream_class_scalar(own))
        {
            tape_stream_refuse(cc, "a logical operator on a value that isn't an integer or a pointer");
        }
        else if (tape_stream_operand(cc, s, top, tape_stream_promote(own)) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            const uint32_t start = slot->start;
            tape_stream_mark(s, top, TAPE_STREAM_TRUTH, slot->cls);
            slot->start = start;
            s->run_count = 0;
            begun = true;
        }
    }
    return begun;
}

// A unary operator's reduction: the operand promoted, then NEG or NOT; `!x` is a truth's operator (as a value, x
// compared with zero). A constant is the generator's to fold, and `+x` is the promotion alone.
static void tape_stream_unary(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t top)
{
    const TapeValue* const v = cc->values + top;
    const uint32_t tv = tape_cc_class(cc, v->type);
    const bool constant = s->slots[top].state == TAPE_STREAM_LAZY && v->kind == TAPE_VALUE_IMM;
    const bool integer = tape_class_in(tv, BUSTER_TAPE_CLASSES_INTEGER) && tv != TAPE_CLASS_BOOL;
    if (constant && integer)
    {
    }
    else if (!integer && !(tv == TAPE_CLASS_PTR && token == TAPE_BANG))
    {
        tape_stream_refuse(cc, "an operator on an operand that isn't an integer");
    }
    else
    {
        const uint32_t cls = tv == TAPE_CLASS_PTR ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_U64 : tape_class_promote(tv);
        if (token == TAPE_BANG)
        {
            if (tape_stream_truth_begin(cc, s, top))
            {
                tape_stream_truth_push(cc, s, TAPE_STREAM_NOT, 0, 0, 0);
            }
        }
        else if (tape_stream_operand(cc, s, top, cls) == BUSTER_TAPE_STREAM_NO_CLASS)
        {
        }
        else if (token != TAPE_PLUS)
        {
            tape_stream_entry(cc, s, token == TAPE_MINUS ? BUSTER_C_TAPE_TYPED_NEG : BUSTER_C_TAPE_TYPED_NOT, cls, 0);
            tape_stream_mark(s, top, TAPE_STREAM_EMITTED, cls);
        }
    }
}

// `*p`: the object a pointer points to. An address constant's is a designator, of which nothing is written; any other
// pointer's value is written, and is the object's address.
static void tape_stream_deref(TapeCC* cc, TapeStream* s, uint32_t top)
{
    const uint32_t tc = tape_cc_class(cc, cc->values[top].type);
    uint32_t symbol = 0;
    int64_t offset = 0;
    if (tape_stream_static_pointer(cc, s, top, &symbol, &offset))
    {
        tape_stream_mark_designator(s, top, symbol, offset, TAPE_STREAM_STEP_DEREF, 0, 0);
    }
    else if (tc != TAPE_CLASS_PTR && tc != TAPE_CLASS_ARRAY)
    {
        tape_stream_refuse(cc, "* of a value that isn't a pointer");
    }
    else if (tape_stream_operand(cc, s, top, BUSTER_C_TAPE_TYPED_CLASS_U64) != BUSTER_TAPE_STREAM_NO_CLASS)
    {
        tape_stream_mark(s, top, TAPE_STREAM_MEMORY, BUSTER_TAPE_STREAM_NO_CLASS);
    }
}

// `&x`. A local's address is a LOCAL_ADDRESS, which marks the local: it lives in the frame. A global object's, at any
// constant offset, is an address constant, of which nothing is written. An object's whose address is written is that
// address.
static void tape_stream_address(TapeCC* cc, TapeStream* s, uint32_t top)
{
    TapeStreamSlot* const slot = s->slots + top;
    const TapeValue* const v = cc->values + top;
    const uint32_t local = slot->state == TAPE_STREAM_LAZY && v->kind == TAPE_VALUE_LOCAL ? v->sym >> BUSTER_TAPE_STREAM_LOCAL_SHIFT : 0u;
    uint32_t symbol = 0;
    int64_t offset = 0;
    if (slot->state == TAPE_STREAM_MEMORY)
    {
        tape_stream_mark(s, top, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_U64);
    }
    else if (tape_stream_static_place(cc, s, top, &symbol, &offset))
    {
        tape_stream_mark_address(s, top, symbol, offset);
    }
    else if (local != 0 && local - 1u < s->local_count - s->local_base)
    {
        tape_stream_flush_below(cc, s, top);
        slot->start = s->count;
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOCAL_ADDRESS, BUSTER_C_TAPE_TYPED_CLASS_U64, local - 1u);
        s->local_flags[s->local_base + local - 1u] |= BUSTER_C_TAPE_TYPED_LOCAL_ADDRESS_TAKEN;
        tape_stream_mark(s, top, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_U64);
    }
    else
    {
        tape_stream_refuse(cc, "the address of something the sink doesn't follow");
    }
}

// A cast's reduction: a CONVERT where the classes differ; a cast to void discards the value. A constant is the
// generator's to convert. An address constant cast to a pointer type is one still; to an integer type it is the
// lowering's, which goes on folding what is added to it.
static void tape_stream_cast(TapeCC* cc, TapeStream* s, uint32_t type, uint32_t top)
{
    const TapeValue* const v = cc->values + top;
    const uint32_t to = tape_stream_class(cc, type);
    const TapeStreamSlot* const slot = s->slots + top;
    uint32_t symbol = 0;
    int64_t offset = 0;
    if (to != BUSTER_C_TAPE_TYPED_CLASS_VOID && tape_stream_static_pointer(cc, s, top, &symbol, &offset))
    {
        if (tape_cc_class(cc, type) == TAPE_CLASS_PTR)
        {
            tape_stream_mark_address(s, top, symbol, offset);
        }
        else
        {
            tape_stream_refuse(cc, "an address constant converted to an integer");
        }
    }
    else if (to == BUSTER_C_TAPE_TYPED_CLASS_VOID)
    {
        if (slot->state != TAPE_STREAM_EMITTED || slot->cls != BUSTER_C_TAPE_TYPED_CLASS_VOID)
        {
            const uint32_t cls = tape_stream_operand(cc, s, top, BUSTER_TAPE_STREAM_NO_CLASS);
            if (cls != BUSTER_TAPE_STREAM_NO_CLASS)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DISCARD, cls, 0);
                tape_stream_mark(s, top, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_VOID);
            }
        }
    }
    else if (!tape_stream_class_scalar(to))
    {
        tape_stream_refuse(cc, "a cast to a class the sink doesn't write");
    }
    else if (slot->state == TAPE_STREAM_LAZY && v->kind == TAPE_VALUE_IMM && tape_stream_class_scalar(tape_stream_class(cc, v->type)))
    {
    }
    else if (slot->state == TAPE_STREAM_LAZY && tape_cc_class(cc, v->type) == tape_cc_class(cc, type))
    {
        // (The same class: the value stays the generator's, read where its entry is written.)
    }
    else
    {
        if (tape_cc_class(cc, type) == TAPE_CLASS_PTR && tape_stream_operand(cc, s, top, BUSTER_TAPE_STREAM_NO_CLASS) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            // (A cast to a pointer type follows a join whole: the lowering puts no conversion to one in its arms.)
            s->slots[top].join = TAPE_STREAM_JOIN_NONE;
        }
        (void)tape_stream_operand(cc, s, top, to);
        // (And a join cast once is a join no more: a later conversion follows the cast's.)
        s->slots[top].join = TAPE_STREAM_JOIN_NONE;
    }
}

// `&&` or `||` arrives: its first operand decides now whether the second runs. The operand's branches, taken where it
// decides the operator's value, wait with the operator for its reduction.
static void tape_stream_logical(TapeCC* cc, bool is_and)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        if (top == 0 || s->pending_count >= BUSTER_TAPE_STREAM_PENDING)
        {
            tape_stream_refuse(cc, "more logical operators and conditionals open than the sink keeps");
        }
        else if (cc->vtop->kind == TAPE_VALUE_IMM)
        {
            tape_stream_refuse(cc, "a constant operand of a logical operator");
        }
        else
        {
            tape_stream_flush_below(cc, s, top);
            TapeStreamPending* const pending = s->pending + s->pending_count;
            *pending = (TapeStreamPending){ .kind = (uint8_t)(is_and ? TAPE_STREAM_AND : TAPE_STREAM_OR), .start = tape_stream_first(s, top) };
            pending->nots = (uint8_t)tape_stream_branch(cc, s, top, !is_and, &pending->chain, false);
            pending->test = s->test;
            s->pending_count += 1u;
            tape_stream_pop(s, top);
        }
    }
}

// A logical operator's reduction: its second operand is a truth, of which the operator is one more.
static void tape_stream_logical_end(TapeCC* cc, TapeStream* s, uint32_t kind, uint32_t top)
{
    if (s->pending_count == 0 || s->pending[s->pending_count - 1u].kind != kind)
    {
        tape_stream_refuse(cc, "a logical operator the sink didn't see arrive");
    }
    else
    {
        s->pending_count -= 1u;
        const TapeStreamPending pending = s->pending[s->pending_count];
        // (A constant second operand is a value as another: the lowering writes its CONST and tests it.)
        if (tape_stream_truth_begin(cc, s, top))
        {
            tape_stream_truth_push(cc, s, kind, pending.chain, pending.nots, pending.test);
            s->slots[top].start = pending.start;
        }
    }
}

// `?`: the condition's branches, taken where it is false, go to the second arm.
static void tape_stream_question(TapeCC* cc)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        if (top == 0 || s->pending_count >= BUSTER_TAPE_STREAM_PENDING)
        {
            tape_stream_refuse(cc, "more logical operators and conditionals open than the sink keeps");
        }
        else if (cc->vtop->kind == TAPE_VALUE_IMM)
        {
            tape_stream_refuse(cc, "a conditional's constant condition");
        }
        else
        {
            tape_stream_flush_below(cc, s, top);
            TapeStreamPending* const pending = s->pending + s->pending_count;
            *pending = (TapeStreamPending){ .kind = TAPE_STREAM_CONDITIONAL, .start = tape_stream_first(s, top) };
            (void)tape_stream_branch(cc, s, top, false, &pending->chain, true);
            s->pending_count += 1u;
            tape_stream_pop(s, top);
        }
    }
}

// A conditional's colon: its first arm's value, at the class it has, and the jump that carries it over the second arm
// (a plain JUMP after a void arm). The jump's class, and the arm's conversion to it, wait for the second arm's class.
static void tape_stream_colon(TapeCC* cc)
{
    TapeStream* s = tape_stream_live(cc);
    if (s != NULL)
    {
        // (A comma in the first arm: its value ends here, in the conditional's own frame.)
        tape_stream_commas(cc, s, true);
        s = s->live ? s : NULL;
    }
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        TapeStreamPending* const pending = s->pending_count != 0 ? s->pending + s->pending_count - 1u : NULL;
        if (top == 0 || pending == NULL || pending->kind != TAPE_STREAM_CONDITIONAL || pending->colon)
        {
            tape_stream_refuse(cc, "a conditional the sink didn't see open");
        }
        else
        {
            TapeStreamSlot* const slot = s->slots + top;
            uint32_t cls = BUSTER_C_TAPE_TYPED_CLASS_VOID;
            if (slot->state != TAPE_STREAM_EMITTED || slot->cls != BUSTER_C_TAPE_TYPED_CLASS_VOID)
            {
                cls = tape_stream_operand(cc, s, top, BUSTER_TAPE_STREAM_NO_CLASS);
            }
            if (cls != BUSTER_TAPE_STREAM_NO_CLASS)
            {
                const uint32_t start = slot->start;
                const bool constant = cls != BUSTER_C_TAPE_TYPED_CLASS_VOID && s->count - start == 1u && s->kinds[start] == BUSTER_C_TAPE_TYPED_CONST;
                const uint32_t tc = tape_cc_class(cc, cc->vtop->type);
                pending->arms = (uint8_t)((constant ? BUSTER_TAPE_STREAM_ARM_FIRST_CONSTANT : 0u) | (tc == TAPE_CLASS_PTR || tc == TAPE_CLASS_ARRAY ? BUSTER_TAPE_STREAM_ARM_POINTER : 0u) |
                                          (slot->join != TAPE_STREAM_JOIN_NONE ? BUSTER_TAPE_STREAM_ARM_JOIN : 0u));
                pending->arm_class = (uint8_t)cls;
                pending->arm_join = slot->join;
                pending->arm_arms = slot->arms;
                pending->arm_jump = slot->jump;
                pending->arm_start = start;
                pending->jump = s->count;
                tape_stream_entry(cc, s, cls == BUSTER_C_TAPE_TYPED_CLASS_VOID ? BUSTER_C_TAPE_TYPED_JUMP : BUSTER_C_TAPE_TYPED_JUMP_VALUE, cls, 0);
                tape_stream_patch(s, pending->chain, s->count);
                pending->chain = 0;
                pending->colon = true;
                // (The arm's place stays the generator's until the reduction: written, so that nothing reads it.)
                tape_stream_mark(s, top, TAPE_STREAM_EMITTED, cls);
                slot->start = start;
            }
        }
    }
}

// A conditional's reduction: both arms at the class they join in (the larger of their promoted classes; a pointer's
// where one is a pointer), the first arm's jump to the end, and the value marked as a join for its conversions.
static void tape_stream_conditional(TapeCC* cc, TapeStream* s, uint32_t top)
{
    if (top < 2u || s->pending_count == 0 || s->pending[s->pending_count - 1u].kind != TAPE_STREAM_CONDITIONAL || !s->pending[s->pending_count - 1u].colon)
    {
        tape_stream_refuse(cc, "a conditional the sink didn't see open");
    }
    else
    {
        s->pending_count -= 1u;
        const TapeStreamPending pending = s->pending[s->pending_count];
        TapeStreamSlot* const first = s->slots + top - 1u;
        TapeStreamSlot* const second = s->slots + top;
        const bool second_void = second->state == TAPE_STREAM_EMITTED && second->cls == BUSTER_C_TAPE_TYPED_CLASS_VOID;
        const uint32_t own = tape_stream_own(cc, s, top);
        const uint32_t tc = tape_cc_class(cc, cc->values[top].type);
        if (pending.arm_class == BUSTER_C_TAPE_TYPED_CLASS_VOID || second_void)
        {
            if (pending.arm_class != BUSTER_C_TAPE_TYPED_CLASS_VOID || !second_void)
            {
                tape_stream_refuse(cc, "a conditional with one void arm");
            }
            else
            {
                tape_stream_target(s, pending.jump, s->count);
                tape_stream_mark(s, top - 1u, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_VOID);
                first->start = pending.start;
            }
        }
        else if (!tape_stream_class_scalar(own))
        {
            tape_stream_refuse(cc, "a conditional's arm of a class the sink doesn't write");
        }
        else
        {
            const uint32_t pa = tape_stream_promote(pending.arm_class);
            const uint32_t pb = tape_stream_promote(own);
            const uint32_t joined = pa > pb ? pa : pb;
            uint32_t arms = pending.arms | (tc == TAPE_CLASS_PTR || tc == TAPE_CLASS_ARRAY ? BUSTER_TAPE_STREAM_ARM_POINTER : 0u) |
                            (second->state == TAPE_STREAM_TRUTH || (second->state == TAPE_STREAM_EMITTED && second->join != TAPE_STREAM_JOIN_NONE) ? BUSTER_TAPE_STREAM_ARM_JOIN : 0u);
            if (pending.arm_class != joined)
            {
                const TapeStreamSlot arm = { .start = pending.arm_start, .jump = pending.arm_jump, .join = pending.arm_join, .arms = pending.arm_arms };
                tape_stream_convert(cc, s, &arm, pending.jump, joined);
            }
            if (s->live && tape_stream_operand(cc, s, top, joined) != BUSTER_TAPE_STREAM_NO_CLASS)
            {
                s->classes[pending.jump] = (uint8_t)joined;
                arms |= s->count - second->start == 1u && s->kinds[second->start] == BUSTER_C_TAPE_TYPED_CONST ? BUSTER_TAPE_STREAM_ARM_SECOND_CONSTANT : 0u;
                tape_stream_target(s, pending.jump, s->count);
                tape_stream_mark(s, top - 1u, TAPE_STREAM_EMITTED, joined);
                first->start = pending.start;
                first->join = TAPE_STREAM_JOIN_CONDITIONAL;
                first->jump = pending.jump;
                first->arms = (uint8_t)arms;
            }
        }
    }
    tape_stream_pop(s, top);
}

// A compound assignment's reduction, operator `token`. The target's old value was read where the operator arrived
// (tape_stream_assign_open). It is converted to the class the operation is done at, the usual conversions' of the
// target's and the right operand's (a shift's: the target's promoted, its count promoted alone); the conversion goes
// right after the read, late where the right operand's entries are written already. Then the right operand, the
// operator (a division or a remainder by a power of two in its normal form), the conversion back and the store. A
// pointer target takes the integer as a long and a PTR_ADD.
static void tape_stream_update(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t top)
{
    const uint32_t target = top - 1u;
    const TapeStreamSlot place = s->slots[target];
    const uint32_t stored = place.cls;
    const uint32_t type = cc->values[target].type;
    const TapeValue* const b = cc->values + top;
    const uint32_t tb = tape_cc_class(cc, b->type);
    const bool b_constant = s->slots[top].state == TAPE_STREAM_LAZY && b->kind == TAPE_VALUE_IMM;
    bool computed = false;
    if (!tape_class_in(tb, BUSTER_TAPE_CLASSES_INTEGER) || tb == TAPE_CLASS_BOOL)
    {
        tape_stream_refuse(cc, "a compound assignment of something that isn't an integer");
    }
    else if (tape_cc_class(cc, type) == TAPE_CLASS_PTR)
    {
        const uint32_t stride = tape_stream_stride(cc, type);
        if (stride == 0)
        {
            tape_stream_refuse(cc, "arithmetic on a pointer to something without a size");
        }
        else if (tape_stream_operand(cc, s, top, BUSTER_C_TAPE_TYPED_CLASS_I64) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            if (token == TAPE_MINUS)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_NEG, BUSTER_C_TAPE_TYPED_CLASS_I64, 0);
            }
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_PTR_ADD, BUSTER_C_TAPE_TYPED_CLASS_U64, stride);
            computed = true;
        }
    }
    else
    {
        const bool shift = token == TAPE_SHL || token == TAPE_SHR;
        const uint32_t pa = tape_stream_promote(stored);
        const uint32_t pb = tape_class_promote(tb);
        const uint32_t cls = shift ? pa : (pa > pb ? pa : pb);
        const uint32_t right = shift ? pb : cls;
        const uint64_t divisor = b_constant ? tape_stream_constant(cls, b->imm) : 0u;
        const bool positive = tape_stream_class_signed(cls) ? (int64_t)divisor > 0 : divisor != 0;
        if (stored != cls && place.jump == s->count)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, cls, 0);
        }
        else if (stored != cls)
        {
            tape_stream_insert(cc, s, place.jump, BUSTER_C_TAPE_TYPED_CONVERT, cls, 0, false);
        }
        if ((token == TAPE_SLASH || token == TAPE_PERCENT) && b_constant && positive && (divisor & (divisor - 1u)) == 0)
        {
            tape_stream_divide(cc, s, token, cls, divisor);
            computed = true;
        }
        else if (tape_stream_operand(cc, s, top, right) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            tape_stream_entry(cc, s, tape_stream_binary_kinds[token], cls, 0);
            computed = true;
        }
        if (computed && stored != cls)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, stored, 0);
        }
    }
    if (computed)
    {
        tape_stream_store(cc, s, place.target, stored, place.row, true);
        tape_stream_mark(s, target, TAPE_STREAM_EMITTED, stored);
    }
}

// An assignment's reduction: the value converted to the target's class and stored; the store leaves the value. A
// compound one is tape_stream_update's.
static void tape_stream_assign(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t top)
{
    const uint32_t target = top - 1u;
    const TapeStreamSlot place = s->slots[target];
    const bool plain = place.state == TAPE_STREAM_PLACE_LOCAL || place.state == TAPE_STREAM_PLACE_GLOBAL || place.state == TAPE_STREAM_PLACE_MEMORY;
    if (top < 2u || (token == TAPE_ASSIGN ? !plain : place.state != TAPE_STREAM_UPDATE))
    {
        tape_stream_refuse(cc, "an assignment the sink didn't see open");
    }
    else if (!plain)
    {
        tape_stream_update(cc, s, token - TAPE_STAR_ASSIGN + TAPE_STAR, top);
    }
    else if (tape_stream_operand(cc, s, top, place.cls) != BUSTER_TAPE_STREAM_NO_CLASS)
    {
        tape_stream_store(cc, s, place.state, place.cls, place.row, true);
        // (A store by name starts at its value; one through an address at the address.)
        s->slots[target].start = place.state == TAPE_STREAM_PLACE_MEMORY ? place.start : s->slots[top].start;
        tape_stream_mark(s, target, TAPE_STREAM_EMITTED, place.cls);
    }
    tape_stream_pop(s, top);
}

// An operator's reduction, before the generator's own: its operands are still what they were.
static void tape_stream_reduce(TapeCC* cc, const TapeOp* op)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        if (top == 0)
        {
            tape_stream_refuse(cc, "an operator without an operand");
        }
        else
        {
            switch (op->kind)
            {
                case TAPE_OP_BINARY:
                    if (top < 2u)
                    {
                        tape_stream_refuse(cc, "an operator without an operand");
                    }
                    else
                    {
                        tape_stream_binary(cc, s, op->token, top);
                    }
                    break;
                case TAPE_OP_UNARY:
                    if (op->token == TAPE_STAR)
                    {
                        tape_stream_deref(cc, s, top);
                    }
                    else if (op->token == TAPE_AMP)
                    {
                        tape_stream_address(cc, s, top);
                    }
                    else if (op->token != TAPE_INC && op->token != TAPE_DEC)
                    {
                        // (`++` and `--` are written where the generator applies them: tape_stream_incdec.)
                        tape_stream_unary(cc, s, op->token, top);
                    }
                    break;
                case TAPE_OP_CAST:
                    tape_stream_cast(cc, s, op->a, top);
                    break;
                case TAPE_OP_ASSIGN:
                    tape_stream_assign(cc, s, op->token, top);
                    break;
                case TAPE_OP_ANDAND:
                case TAPE_OP_OROR:
                    tape_stream_logical_end(cc, s, op->kind == TAPE_OP_ANDAND ? TAPE_STREAM_AND : TAPE_STREAM_OR, top);
                    break;
                case TAPE_OP_TERNARY:
                    tape_stream_conditional(cc, s, top);
                    break;
                default:
                    tape_stream_refuse(cc, "an operator the sink doesn't write");
                    break;
            }
        }
    }
}

// After the generator's own reduction: what it left must be of the class the sink wrote, or the two disagree about the
// operator's type and the function is the lowering's.
static void tape_stream_reduced(TapeCC* cc)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        const TapeStreamSlot* const slot = s->slots + top;
        const uint32_t cls = slot->state == TAPE_STREAM_TRUTH ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_I32 : (uint32_t)slot->cls;
        if (top != 0 && (slot->state == TAPE_STREAM_EMITTED || slot->state == TAPE_STREAM_TRUTH) && cls != tape_stream_class(cc, cc->vtop->type))
        {
            tape_stream_refuse(cc, "an operator whose class the sink and the generator give differently");
        }
    }
}

// A member taken, before the generator moves its value: `x.m` is x's place moved by the member's offset, `p->m` the
// object p points to moved the same. Of a designator, or through an address constant, it is a designator whose last
// step the member is. After an address that is written it is CONST.U64 of the offset and PTR_ADD 1 (nothing at offset
// 0), which leave the member's address.
static void tape_stream_member(TapeCC* cc, const TapeValue* value, uint32_t name, bool arrow)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        const uint32_t type = value->type;
        const uint32_t tc = tape_cc_class(cc, type);
        const bool pointer = tc == TAPE_CLASS_PTR || tc == TAPE_CLASS_ARRAY;
        const uint32_t record = arrow && pointer ? tape_cc_pointee(cc, type) : type;
        const uint64_t member = (record & BUSTER_TAPE_TYPE_DEPTH) == 0 && arrow == pointer ? tape_cc_member_find(cc, record >> BUSTER_TAPE_TYPE_SHIFT, name) : 0u;
        const uint32_t member_type = (uint32_t)member;
        const uint32_t member_offset = (uint32_t)(member >> 32) & BUSTER_TAPE_MEMBER_OFFSET_MASK;
        TapeStreamSlot* const slot = s->slots + top;
        uint32_t symbol = 0;
        int64_t offset = 0;
        if (value != cc->vtop || top == 0)
        {
            tape_stream_refuse(cc, "a member of something that isn't the expression's value");
        }
        else if (member == 0)
        {
            // (The generator's to refuse.)
        }
        else if (tape_cc_class(cc, member_type) == TAPE_CLASS_BITFIELD)
        {
            tape_stream_refuse(cc, "a bit-field");
        }
        else if (arrow ? tape_stream_static_pointer(cc, s, top, &symbol, &offset) : tape_stream_static_place(cc, s, top, &symbol, &offset))
        {
            tape_stream_mark_designator(s, top, symbol, offset, TAPE_STREAM_STEP_MEMBER, (int64_t)member_offset, 0);
        }
        else if (!arrow && slot->state != TAPE_STREAM_MEMORY)
        {
            tape_stream_refuse(cc, "a member of a record the sink doesn't follow");
        }
        else if (!arrow || tape_stream_operand(cc, s, top, BUSTER_C_TAPE_TYPED_CLASS_U64) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            if (member_offset != 0)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_U64, (uint64_t)member_offset);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_PTR_ADD, BUSTER_C_TAPE_TYPED_CLASS_U64, 1);
            }
            tape_stream_mark(s, top, TAPE_STREAM_MEMORY, BUSTER_TAPE_STREAM_NO_CLASS);
        }
    }
}

// `a[i]` closes, before the generator's own reduction: the element. A constant subscript of an address constant is a
// designator whose last step it is; any other is the pointer moved (tape_stream_pointer_sum), which leaves the
// element's address.
static void tape_stream_index(TapeCC* cc)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        if (top < 2u)
        {
            tape_stream_refuse(cc, "a subscript without its operands");
        }
        else
        {
            const uint32_t left = top - 1u;
            const uint32_t tl = tape_cc_class(cc, cc->values[left].type);
            const uint32_t tr = tape_cc_class(cc, cc->values[top].type);
            const bool left_pointer = tl == TAPE_CLASS_PTR || tl == TAPE_CLASS_ARRAY;
            const bool right_pointer = tr == TAPE_CLASS_PTR || tr == TAPE_CLASS_ARRAY;
            const uint32_t pointer = left_pointer ? left : top;
            const uint32_t integer = left_pointer ? top : left;
            const TapeValue* const k = cc->values + integer;
            const uint32_t stride = left_pointer != right_pointer ? tape_stream_stride(cc, cc->values[pointer].type) : 0u;
            const bool constant = s->slots[integer].state == TAPE_STREAM_LAZY && k->kind == TAPE_VALUE_IMM && tape_class_in(tape_cc_class(cc, k->type), BUSTER_TAPE_CLASSES_INTEGER);
            uint32_t symbol = 0;
            int64_t offset = 0;
            if (left_pointer == right_pointer)
            {
                tape_stream_refuse(cc, "a subscript whose operands aren't a pointer and an integer");
            }
            else if (constant && stride != 0 && tape_stream_static_pointer(cc, s, pointer, &symbol, &offset))
            {
                tape_stream_mark_designator(s, left, symbol, offset, TAPE_STREAM_STEP_INDEX, k->imm, stride);
            }
            else
            {
                const uint32_t start = tape_stream_pointer_sum(cc, s, pointer, integer, stride, false);
                if (start != UINT32_MAX)
                {
                    tape_stream_mark(s, left, TAPE_STREAM_MEMORY, BUSTER_TAPE_STREAM_NO_CLASS);
                    s->slots[left].start = start;
                }
            }
            tape_stream_pop(s, top);
        }
    }
}

// `++` or `--` of the object on top, before the generator applies it. The lowering's forms, the operation done at the
// object's promoted class (a pointer's a PTR_ADD of one element, down by a NEG):
//   - a local or a global named directly: its read; DUP for a postfix operator; the operation; a store that leaves the
//     new value (prefix) or a set that leaves the old one under it (postfix);
//   - through an address, prefix: DUP of the address; LOAD; the operation; STORE;
//   - through an address, postfix: the address set in a hidden local and the old value in another, which stays as the
//     result; then the address, the old value, the operation and SET.
static void tape_stream_incdec(TapeCC* cc, uint32_t token, bool postfix)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        TapeStreamSlot* const slot = s->slots + top;
        const uint32_t type = cc->vtop->type;
        const uint32_t tc = tape_cc_class(cc, type);
        const uint32_t cls = tape_stream_classes[tc];
        const bool pointer = tc == TAPE_CLASS_PTR;
        const uint32_t stride = pointer ? tape_stream_stride(cc, type) : 1u;
        const bool down = token == TAPE_DEC;
        uint32_t row = 0;
        uint32_t target = TAPE_STREAM_LAZY;
        if (top == 0 || !tape_stream_class_scalar(cls) || (tape_cc_own_qualifiers(type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0 || stride == 0)
        {
            tape_stream_refuse(cc, "an increment or a decrement of an object of a class the sink doesn't write");
        }
        else
        {
            target = tape_stream_target_place(cc, s, top, cls, &row);
        }
        if (target != TAPE_STREAM_LAZY)
        {
            const uint32_t promoted = tape_stream_promote(cls);
            if (target != TAPE_STREAM_PLACE_MEMORY)
            {
                tape_stream_flush_below(cc, s, top);
                slot->start = s->count;
                tape_stream_entry(cc, s, target == TAPE_STREAM_PLACE_LOCAL ? BUSTER_C_TAPE_TYPED_LOCAL : BUSTER_C_TAPE_TYPED_GLOBAL, cls, row);
                if (postfix)
                {
                    tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, cls, 0);
                }
            }
            else if (!postfix)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, BUSTER_C_TAPE_TYPED_CLASS_U64, 0);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOAD, cls, 0);
            }
            else
            {
                const uint64_t address = tape_stream_owner(cc, s, slot->start, BUSTER_C_TAPE_TYPED_CLASS_U64, cls);
                const uint64_t old = address | 1u;
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SET_LOCAL, BUSTER_C_TAPE_TYPED_CLASS_U64, address);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOCAL, BUSTER_C_TAPE_TYPED_CLASS_U64, address);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOAD, cls, 0);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_STORE_LOCAL, cls, old);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOCAL, BUSTER_C_TAPE_TYPED_CLASS_U64, address);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOCAL, cls, old);
            }
            if (pointer)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I64, 1);
                if (down)
                {
                    tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_NEG, BUSTER_C_TAPE_TYPED_CLASS_I64, 0);
                }
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_PTR_ADD, BUSTER_C_TAPE_TYPED_CLASS_U64, stride);
            }
            else
            {
                if (promoted != cls)
                {
                    tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, promoted, 0);
                }
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, promoted, 1);
                tape_stream_entry(cc, s, down ? BUSTER_C_TAPE_TYPED_SUB : BUSTER_C_TAPE_TYPED_ADD, promoted, 0);
                if (promoted != cls)
                {
                    tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, cls, 0);
                }
            }
            tape_stream_store(cc, s, target, cls, row, !postfix);
            tape_stream_mark(s, top, TAPE_STREAM_EMITTED, cls);
        }
    }
}

// A call's reduction, once the generator has checked it: each argument at its parameter's class (a variadic one
// promoted), then the CALL. Its row was numbered where it opened; its arguments' classes wait in the order the calls
// close, and the function's end puts them in the rows' order.
static void tape_stream_call(TapeCC* cc, const TapeValue* callee, uint32_t function_type, bool through_pointer)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t index = (uint32_t)(callee - cc->values);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        const uint32_t argc = top - index;
        const TapeType* const function = cc->types + (function_type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t result = tape_stream_class(cc, function->inner);
        const bool variadic = (function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0;
        if (s->slots[index].state != TAPE_STREAM_CALLEE || through_pointer || callee->kind != TAPE_VALUE_GLOBAL)
        {
            tape_stream_refuse(cc, "a call that isn't a direct call of a function");
        }
        else if ((function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 || argc < function->count || (argc > function->count && !variadic))
        {
            tape_stream_refuse(cc, "a call without a prototype's arguments");
        }
        else if (result != BUSTER_C_TAPE_TYPED_CLASS_VOID && !tape_stream_class_scalar(result))
        {
            tape_stream_refuse(cc, "a call whose result's class the sink doesn't write");
        }
        else if ((cc->compiled->sym_calls[callee->sym] & BUSTER_TAPE_CALL_NORETURN) != 0)
        {
            tape_stream_refuse(cc, "a call of a noreturn function");
        }
        else if (argc > BUSTER_TAPE_STREAM_ARGUMENTS - s->argument_count - s->scratch_count)
        {
            tape_stream_refuse(cc, "the unit's stream is full");
        }
        else
        {
            const uint32_t row = s->call_base + s->slots[index].row;
            const uint32_t* const params = cc->params + function->first;
            const uint32_t first = s->scratch_count;
            for (uint32_t i = 0; i < argc && s->live; i += 1)
            {
                const uint32_t own = tape_stream_value_class(cc, cc->values[index + 1u + i].type);
                const uint32_t to = i < function->count ? tape_stream_class(cc, params[i]) : (tape_stream_class_scalar(own) ? tape_stream_promote(own) : (uint32_t)BUSTER_TAPE_STREAM_NO_CLASS);
                if (!tape_stream_class_scalar(to))
                {
                    tape_stream_refuse(cc, "an argument of a class the sink doesn't write");
                }
                else if (tape_stream_operand(cc, s, index + 1u + i, to) != BUSTER_TAPE_STREAM_NO_CLASS)
                {
                    s->argument_scratch[first + i] = (uint8_t)to;
                }
            }
            if (s->live)
            {
                const uint32_t start = argc != 0 ? s->slots[index + 1u].start : s->count;
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CALL, result, row - s->call_base);
                s->scratch_count = first + argc;
                s->call_targets[row] = callee->sym;
                s->call_first[row] = first;
                s->call_argument_counts[row] = argc;
                s->call_variadic[row] = (uint8_t)variadic;
                s->call_result_classes[row] = (uint8_t)result;
                s->slots[index].start = start;
                tape_stream_mark(s, index, TAPE_STREAM_EMITTED, result);
            }
        }
        for (uint32_t i = index + 1u; i <= top; i += 1)
        {
            tape_stream_pop(s, i);
        }
    }
}

// An automatic scalar's initializer: its value converted and SET, which leaves nothing.
static void tape_stream_initialize(TapeCC* cc, bool is_static, int32_t base, uint32_t type)
{
    TapeStream* const s = is_static ? NULL : tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        const uint32_t cls = tape_stream_class(cc, type);
        const uint32_t local = s->declared;
        if (top == 0 || base != s->declared_base || local >= s->local_count - s->local_base || s->local_classes[s->local_base + local] != cls)
        {
            tape_stream_refuse(cc, "an initializer of something that isn't the scalar local just declared");
        }
        else if (tape_stream_operand(cc, s, top, cls) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SET_LOCAL, cls, local);
        }
        if (top != 0)
        {
            tape_stream_pop(s, top);
        }
    }
}

// An expression statement's value, which nobody uses: a DISCARD of its class, but for a void one.
static void tape_stream_discard(TapeCC* cc, const TapeValue* value)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(value - cc->values);
        if (top == 0 || top != (uint32_t)(cc->vtop - cc->values))
        {
            tape_stream_refuse(cc, "a statement without a value on top");
        }
        else
        {
            const TapeStreamSlot* const slot = s->slots + top;
            if (slot->state != TAPE_STREAM_EMITTED || slot->cls != BUSTER_C_TAPE_TYPED_CLASS_VOID)
            {
                const uint32_t cls = tape_stream_operand(cc, s, top, BUSTER_TAPE_STREAM_NO_CLASS);
                if (cls != BUSTER_TAPE_STREAM_NO_CLASS)
                {
                    tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DISCARD, cls, 0);
                }
            }
            tape_stream_pop(s, top);
        }
    }
}

// The comma operator, its left operand on top: a value discarded. The right operand's value, which takes its place, is
// finished where the comma's frame closes or its next comma arrives (tape_stream_commas).
static void tape_stream_comma(TapeCC* cc)
{
    TapeStream* s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_commas(cc, s, true);
        s = s->live ? s : NULL;
    }
    if (s != NULL)
    {
        const uint32_t depth = (uint32_t)(cc->otop - cc->ops);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        // A left operand's effect is a call or a store among its own entries: without one the lowering folds a constant
        // right operand with the whole comma.
        const TapeStreamSlot left = s->slots[top];
        const bool owned = left.state == TAPE_STREAM_EMITTED || left.state == TAPE_STREAM_TRUTH || left.state == TAPE_STREAM_MEMORY || left.state == TAPE_STREAM_PLACE_MEMORY || left.state == TAPE_STREAM_UPDATE;
        const uint32_t first = owned ? left.start : s->count;
        tape_stream_discard(cc, cc->vtop);
        bool effect = false;
        for (uint32_t i = first; i < s->count; i += 1)
        {
            effect |= s->kinds[i] >= BUSTER_C_TAPE_TYPED_STORE && s->kinds[i] <= BUSTER_C_TAPE_TYPED_CALL;
        }
        if (s->live && s->comma_count >= BUSTER_TAPE_OP_STACK)
        {
            tape_stream_refuse(cc, "more comma operators than the sink follows");
        }
        else if (s->live)
        {
            s->commas[s->comma_count] = (TapeStreamComma){ .depth = depth, .frame = s->frame_ids[depth], .slot = top, .first = first, .effect = effect };
            s->comma_count += 1u;
        }
    }
}

// `return e;`: the value at the result's class, and RETURN.
static void tape_stream_return(TapeCC* cc, const TapeValue* value, uint32_t result_type)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(value - cc->values);
        const uint32_t cls = tape_stream_class(cc, result_type);
        if (top == 0 || top != (uint32_t)(cc->vtop - cc->values) || !tape_stream_class_scalar(cls) || cls != s->result_class)
        {
            tape_stream_refuse(cc, "a return of something that isn't the function's scalar result");
        }
        else
        {
            if (tape_stream_operand(cc, s, top, cls) != BUSTER_TAPE_STREAM_NO_CLASS)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_RETURN, cls, 0);
                s->jumped = true;
            }
            tape_stream_pop(s, top);
        }
    }
}

static inline bool tape_stream_jumps(uint32_t kind)
{
    return kind == BUSTER_C_TAPE_TYPED_BRANCH_FALSE || kind == BUSTER_C_TAPE_TYPED_BRANCH_TRUE || kind == BUSTER_C_TAPE_TYPED_JUMP || kind == BUSTER_C_TAPE_TYPED_JUMP_VALUE;
}

// How far the function's inserts, sorted by their places, move a jump's target `target` (an entry of the unit's, as
// they stand before any is put in): by every insert before it, and by those at it that a jump goes past.
static uint32_t tape_stream_moved(const TapeStream* s, uint32_t target)
{
    uint32_t low = 0;
    uint32_t high = s->insert_count;
    while (low < high)
    {
        const uint32_t middle = (low + high) / 2u;
        if (s->inserts[middle].at < target)
        {
            low = middle + 1u;
        }
        else
        {
            high = middle;
        }
    }
    uint32_t moved = low;
    while (low < s->insert_count && s->inserts[low].at == target)
    {
        moved += (uint32_t)s->inserts[low].inside;
        low += 1u;
    }
    return moved;
}

// The function's end: its last return, its late conversions in their places, its arguments in its rows' order, and its
// record; or, refused, its columns given back and the reason recorded.
static void tape_stream_function_end(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    (void)type;
    TapeStream* const s = cc->compiled->stream;
    if (s != NULL && s->inside)
    {
        TapeStream* const live = tape_stream_live(cc);
        if (live != NULL)
        {
            // The lowering ends a void function with a return, and main with its 0, whatever came before; another
            // function ends where its last statement does (control that reaches its end leaves the path).
            if (s->result_class == BUSTER_C_TAPE_TYPED_CLASS_VOID)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_RETURN, BUSTER_C_TAPE_TYPED_CLASS_VOID, 0);
            }
            else if (name == cc->id_main)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_RETURN, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
            }
            if (s->pending_count != 0 || s->pending_exits != 0)
            {
                tape_stream_refuse(cc, "a logical operator or a conditional that opened and didn't close");
            }
            for (uint32_t l = 0; l < s->label_count && s->live; l += 1)
            {
                if (s->label_chains[l] != 0)
                {
                    tape_stream_refuse(cc, "a goto whose label the function doesn't define");
                }
            }
            for (uint32_t c = s->call_base; c < s->call_count && s->live; c += 1)
            {
                if (s->call_argument_counts[c] == UINT32_MAX)
                {
                    tape_stream_refuse(cc, "a call that opened and didn't close");
                }
            }
            if (s->live && s->insert_count > BUSTER_TAPE_STREAM_ENTRIES - s->count)
            {
                tape_stream_refuse(cc, "the unit's stream is full");
            }
            // The hidden locals, after the declared ones, their owners in the order the lowering reaches them: by where
            // each one's entries start, and of two that start at one entry the outer, which the sink met last, first.
            const uint32_t declared = s->local_count - s->local_base;
            uint32_t numbers[BUSTER_TAPE_STREAM_OWNERS];
            uint16_t order[BUSTER_TAPE_STREAM_OWNERS];
            for (uint32_t i = 0; i < s->owner_count; i += 1)
            {
                uint32_t at = i;
                while (at != 0 && s->owner_starts[order[at - 1u]] >= s->owner_starts[i])
                {
                    order[at] = order[at - 1u];
                    at -= 1u;
                }
                order[at] = (uint16_t)i;
            }
            uint32_t hidden = 0;
            for (uint32_t i = 0; i < s->owner_count; i += 1)
            {
                numbers[order[i]] = declared + hidden;
                hidden += 1u + (uint32_t)(s->owner_classes[order[i]][1] != BUSTER_C_TAPE_TYPED_CLASS_VOID);
            }
            if (s->live && (hidden > BUSTER_TAPE_STREAM_LOCALS - s->local_count || declared + hidden > BUSTER_TAPE_STREAM_FUNCTION_LOCALS))
            {
                tape_stream_refuse(cc, "a local the sink can't number");
            }
            for (uint32_t i = 0; i < s->owner_count && s->live; i += 1)
            {
                const uint8_t* const classes = s->owner_classes[order[i]];
                for (uint32_t k = 0; k < 2u; k += 1)
                {
                    if (k == 0 || classes[k] != BUSTER_C_TAPE_TYPED_CLASS_VOID)
                    {
                        s->local_classes[s->local_count] = classes[k];
                        s->local_flags[s->local_count] = 0;
                        s->local_count += 1u;
                    }
                }
            }
            for (uint32_t i = s->entry_base; i < s->count && s->owner_count != 0 && s->live; i += 1)
            {
                const uint32_t kind = s->kinds[i];
                const uint64_t value = s->values[i];
                if ((kind == BUSTER_C_TAPE_TYPED_LOCAL || kind == BUSTER_C_TAPE_TYPED_STORE_LOCAL || kind == BUSTER_C_TAPE_TYPED_SET_LOCAL) && (value & BUSTER_TAPE_STREAM_HIDDEN_LOCAL) != 0)
                {
                    s->values[i] = numbers[(uint32_t)value >> 1] + ((uint32_t)value & 1u);
                }
            }
            for (uint32_t i = 0; i < s->insert_count && s->live; i += 1)
            {
                const uint64_t value = s->inserts[i].value;
                if (s->inserts[i].kind == BUSTER_C_TAPE_TYPED_LOCAL && (value & BUSTER_TAPE_STREAM_HIDDEN_LOCAL) != 0)
                {
                    s->inserts[i].value = numbers[(uint32_t)value >> 1] + ((uint32_t)value & 1u);
                }
            }
        }
        if (s->live && cc->bail == NULL)
        {
            // The late entries, each before the entry it was kept for; those of one place in the order they came.
            // (Sorted by insertion: a function has few.)
            for (uint32_t i = 1; i < s->insert_count; i += 1)
            {
                const TapeStreamInsert insert = s->inserts[i];
                uint32_t at = i;
                while (at != 0 && s->inserts[at - 1u].at > insert.at)
                {
                    s->inserts[at] = s->inserts[at - 1u];
                    at -= 1u;
                }
                s->inserts[at] = insert;
            }
            // A jump's target moves with the entries put in before it; one put in at the target itself is the target
            // (a conversion of the value every path brings there), unless a jump there goes past it.
            for (uint32_t i = 0; i < s->insert_count; i += 1)
            {
                if (tape_stream_jumps(s->inserts[i].kind))
                {
                    s->inserts[i].value += tape_stream_moved(s, s->entry_base + (uint32_t)s->inserts[i].value);
                }
            }
            for (uint32_t i = s->entry_base; i < s->count && s->insert_count != 0; i += 1)
            {
                if (tape_stream_jumps(s->kinds[i]))
                {
                    s->values[i] += tape_stream_moved(s, s->entry_base + (uint32_t)s->values[i]);
                }
            }
            uint32_t from = s->count;
            uint32_t to = s->count + s->insert_count;
            s->count = to;
            for (uint32_t i = s->insert_count; i != 0; i -= 1)
            {
                const TapeStreamInsert insert = s->inserts[i - 1u];
                while (from > insert.at)
                {
                    from -= 1u;
                    to -= 1u;
                    s->kinds[to] = s->kinds[from];
                    s->classes[to] = s->classes[from];
                    s->values[to] = s->values[from];
                }
                to -= 1u;
                s->kinds[to] = insert.kind;
                s->classes[to] = insert.cls;
                s->values[to] = insert.value;
            }
            // The arguments' classes, each call's span where its row's order puts it.
            for (uint32_t c = s->call_base; c < s->call_count; c += 1)
            {
                const uint32_t first = s->call_first[c];
                const uint32_t count = s->call_argument_counts[c];
                memcpy(s->argument_classes + s->argument_count, s->argument_scratch + first, count);
                s->call_first[c] = s->argument_count - s->argument_base;
                s->argument_count += count;
            }
            s->functions[s->function_count] = (CTapeStreamFunction){
                .symbol = sym,
                .kinds = s->kinds + s->entry_base,
                .classes = s->classes + s->entry_base,
                .values = s->values + s->entry_base,
                .count = s->count - s->entry_base,
                .local_classes = s->local_classes + s->local_base,
                .local_flags = s->local_flags + s->local_base,
                .local_count = s->local_count - s->local_base,
                .parameter_count = s->parameter_count,
                .result_class = s->result_class,
                .call_targets = s->call_targets + s->call_base,
                .call_first = s->call_first + s->call_base,
                .call_argument_counts = s->call_argument_counts + s->call_base,
                .call_variadic = s->call_variadic + s->call_base,
                .call_result_classes = s->call_result_classes + s->call_base,
                .argument_classes = s->argument_classes + s->argument_base,
                .call_count = s->call_count - s->call_base,
                .argument_count = s->argument_count - s->argument_base,
            };
            s->function_count += 1u;
        }
        else
        {
            s->count = s->entry_base;
            s->local_count = s->local_base;
            s->call_count = s->call_base;
            s->argument_count = s->argument_base;
            if (cc->bail == NULL && s->function_count < BUSTER_TAPE_STREAM_FUNCTIONS)
            {
                s->functions[s->function_count] = (CTapeStreamFunction){ .symbol = sym, .refusal = s->refusal != NULL ? s->refusal : "the sink refused the function" };
                s->function_count += 1u;
            }
        }
        s->live = false;
        s->inside = false;
        s->bracket_volatile = false;
    }
}

#endif

#endif
