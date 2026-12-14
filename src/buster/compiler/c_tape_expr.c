// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's expressions (#3743). Included by c_tape_cc.c.
//
// Layout:
//   tape_cc_dead_enter, tape_cc_dead_leave     code that isn't kept: a constant's other arm, sizeof's operand
//   tape_cc_assign, tape_cc_incdec             assignments
//   tape_cc_call, tape_cc_builtin              calls
//   tape_cc_reduce                             the top operator applied
//   tape_expr_*                                what each operator token does when it arrives
//   tape_cc_operand_slow                       the operands that aren't a name or a small constant
//   tape_cc_expr                               the loop
//
// The loop is an operator-precedence parser with two states. In the operand state one multiway jump decides on a
// PAIR of tokens: an identifier or a small constant together with the operator or terminator after it, which is how
// most of an expression's tokens come (`x )`, `x ,`, `x ;`, `p ->`, `f (`, `0 )`). Measured on the 9700X over
// sqlite3.c's stream, a multiway jump per token mispredicts 0.43 times a token at 22 to 28 cycles each, and a jump
// per pair 0.30 times: the guess costs more than the work, so the loop is built to guess less often. A member's
// name after `.` or `->` is taken by a compare, never by a jump.

#ifndef BUSTER_C_TAPE_EXPR_C
#define BUSTER_C_TAPE_EXPR_C

#include "buster/compiler/c_tape_values.c"

#define BUSTER_TAPE_EXPR_NO_COMMA 1u   // an assignment-expression: a comma at its bottom ends it
#define BUSTER_TAPE_EXPR_DISCARD 2u    // nobody uses the value: an expression statement

#define BUSTER_TAPE_OP_CONSTANT 0x01u  // a logical operator or a conditional whose left operand was a constant,
#define BUSTER_TAPE_OP_TRUE 0x02u      // true
#define BUSTER_TAPE_OP_ELSE 0x04u      // a conditional past its colon
#define BUSTER_TAPE_OP_IMM_ARM 0x08u   // a conditional whose first arm was a constant (loaded as 64 bits),
#define BUSTER_TAPE_OP_NULL_ARM 0x10u  // and zero: a null pointer constant
#define BUSTER_TAPE_FORMAT_PARTIAL 255u // a conditional format's set: a literal arm beside another (tape_cc_format_arms)
#define BUSTER_TAPE_OP_LITERAL_ARM 0x20u // a conditional whose first arm was a string literal (the bit is a _Generic's frame's below)
#define BUSTER_TAPE_OP_GENERIC_CONTROL 0x20u // _Generic's frame while its controlling expression is read
#define BUSTER_TAPE_OP_GENERIC_DEAD 0x40u    // ... while an association that isn't the chosen one is read
#define BUSTER_TAPE_OP_HIGH_ARM 0x80u  // a conditional's constant first arm whose upper 32 bits aren't zero (a negative one)
// A conditional's pointer arm beside an integer one that is no null pointer constant, under a constant condition or not.
#define BUSTER_TAPE_CONDITIONAL_MISMATCH_REASON "a conditional of a pointer and an integer that isn't a null pointer constant (-Wconditional-type-mismatch)"
#define BUSTER_TAPE_OP_COMMA 0x01u     // a parenthesis's frame or an expression's bottom: a comma operator at its level (#3820)
#define BUSTER_TAPE_OP_MACRO 0x02u     // a parenthesis's frame: a macro's body wrote it (#3820)
// A call's frame: its arguments that are a 0 an operation made, a bit for each of the first seven and one for the rest
// (tape_expr_comma, #3820).
#define BUSTER_TAPE_OP_DECLARATION 0x01u // an assignment's frame: a statement expression's declaration initializes its
                                         // object, which isn't an effect where nothing is evaluated (#3820)
#define BUSTER_TAPE_GENERIC_TYPES 64u   // a _Generic's associations' types the path compares with each other (#3820)
#define BUSTER_TAPE_LOGICAL_MACRO 0x100u // a logical operator's c, beside its left operand's class: a macro's body wrote it

typedef enum TapeBuiltin
{
    TAPE_BUILTIN_VA_START,
    TAPE_BUILTIN_VA_END,
    TAPE_BUILTIN_VA_COPY,
    TAPE_BUILTIN_EXPECT,
    TAPE_BUILTIN_INFF,
    TAPE_BUILTIN_INF,
    TAPE_BUILTIN_NANF,
    TAPE_BUILTIN_NAN,
    TAPE_BUILTIN_CLZ,
    TAPE_BUILTIN_CLZLL,
    TAPE_BUILTIN_CTZ,
    TAPE_BUILTIN_CTZLL,
    TAPE_BUILTIN_BSWAP16,
    TAPE_BUILTIN_BSWAP32,
    TAPE_BUILTIN_BSWAP64,
    TAPE_BUILTIN_UNREACHABLE,
    TAPE_BUILTIN_TRAP,
    TAPE_BUILTIN_ATOMIC_LOAD,
    TAPE_BUILTIN_ATOMIC_STORE,
    TAPE_BUILTIN_SYNCHRONIZE,
    TAPE_BUILTIN_POPCOUNT,
    TAPE_BUILTIN_POPCOUNTLL,
    TAPE_BUILTIN_ROTL32,
    TAPE_BUILTIN_ROTL64,
    TAPE_BUILTIN_ROTR32,
    TAPE_BUILTIN_ROTR64,
    TAPE_BUILTIN_ASSUME,
    TAPE_BUILTIN_PREFETCH,
    TAPE_BUILTIN_BIT_CAST,     // __builtin_bit_cast's call, whose keyword (TAPE_KW_BIT_CAST) opens it its own way
    TAPE_BUILTIN_ATOMIC_ADD_FETCH,
    TAPE_BUILTIN_ATOMIC_SUB_FETCH,
    TAPE_BUILTIN_ATOMIC_FETCH_ADD,
    TAPE_BUILTIN_ATOMIC_FETCH_SUB,
    TAPE_BUILTIN_ATOMIC_EXCHANGE,
    TAPE_BUILTIN_ATOMIC_COMPARE_EXCHANGE,
    TAPE_BUILTIN_ATOMIC_FETCH_OR,
    TAPE_BUILTIN_ATOMIC_FETCH_AND,
    TAPE_BUILTIN_ATOMIC_FETCH_XOR,
    TAPE_BUILTIN_ATOMIC_OR_FETCH,
    TAPE_BUILTIN_ATOMIC_AND_FETCH,
    TAPE_BUILTIN_ATOMIC_XOR_FETCH,
    TAPE_BUILTIN_ATOMIC_FETCH_MIN, // after the bitwise ones, in the same lock cmpxchg loop (#4252)
    TAPE_BUILTIN_ATOMIC_FETCH_MAX,
    TAPE_BUILTIN_ATOMIC_MIN_FETCH,
    TAPE_BUILTIN_ATOMIC_MAX_FETCH,
    TAPE_BUILTIN_INFL,
    TAPE_BUILTIN_NANL,
    TAPE_BUILTIN_ISNAN,
    TAPE_BUILTIN_CONSTANT_P,   // a keyword's (TAPE_KW_CONSTANT_P), no name's binding: tape_cc_constant_p
    TAPE_BUILTIN_NANS,         // the signaling NaNs (#4252)
    TAPE_BUILTIN_NANSL,
    TAPE_BUILTIN_NANSF,
    TAPE_BUILTIN_COUNT,
    // The vector builtins (c_tape_vector.c's TapeVectorBuiltin from here on), bound once a unit has the intrinsic
    // headers.
    TAPE_BUILTIN_VECTOR = 64
} TapeBuiltin;

_Static_assert(TAPE_BUILTIN_COUNT <= TAPE_BUILTIN_VECTOR, "the vector builtins come after the others");

typedef struct TapeBuiltinName TapeBuiltinName;
struct TapeBuiltinName
{
    const char* text;
    uint8_t builtin;
};

static const TapeBuiltinName tape_builtin_names[] = {
    { "__builtin_va_start", TAPE_BUILTIN_VA_START },
    { "__builtin_va_end", TAPE_BUILTIN_VA_END },
    { "__builtin_va_copy", TAPE_BUILTIN_VA_COPY },
    { "__builtin_expect", TAPE_BUILTIN_EXPECT },
    { "__builtin_inff", TAPE_BUILTIN_INFF },
    { "__builtin_huge_valf", TAPE_BUILTIN_INFF },
    { "__builtin_inf", TAPE_BUILTIN_INF },
    { "__builtin_huge_val", TAPE_BUILTIN_INF },
    { "__builtin_nanf", TAPE_BUILTIN_NANF },
    { "__builtin_nan", TAPE_BUILTIN_NAN },
    { "__builtin_infl", TAPE_BUILTIN_INFL },
    { "__builtin_huge_vall", TAPE_BUILTIN_INFL },
    { "__builtin_nanl", TAPE_BUILTIN_NANL },
    { "__builtin_nans", TAPE_BUILTIN_NANS },
    { "__builtin_nansl", TAPE_BUILTIN_NANSL },
    { "__builtin_nansf", TAPE_BUILTIN_NANSF },
    { "__builtin_isnan", TAPE_BUILTIN_ISNAN },
    { "__builtin_clz", TAPE_BUILTIN_CLZ },
    { "__builtin_clzl", TAPE_BUILTIN_CLZLL },
    { "__builtin_clzll", TAPE_BUILTIN_CLZLL },
    { "__builtin_ctz", TAPE_BUILTIN_CTZ },
    { "__builtin_ctzl", TAPE_BUILTIN_CTZLL },
    { "__builtin_ctzll", TAPE_BUILTIN_CTZLL },
    { "__builtin_bswap16", TAPE_BUILTIN_BSWAP16 },
    { "__builtin_bswap32", TAPE_BUILTIN_BSWAP32 },
    { "__builtin_bswap64", TAPE_BUILTIN_BSWAP64 },
    { "__builtin_unreachable", TAPE_BUILTIN_UNREACHABLE },
    { "__builtin_trap", TAPE_BUILTIN_TRAP },
    { "__atomic_load_n", TAPE_BUILTIN_ATOMIC_LOAD },
    { "__atomic_store_n", TAPE_BUILTIN_ATOMIC_STORE },
    { "__sync_synchronize", TAPE_BUILTIN_SYNCHRONIZE },
    { "__builtin_popcount", TAPE_BUILTIN_POPCOUNT },
    { "__builtin_popcountl", TAPE_BUILTIN_POPCOUNTLL },
    { "__builtin_popcountll", TAPE_BUILTIN_POPCOUNTLL },
    { "__builtin_rotateleft32", TAPE_BUILTIN_ROTL32 },
    { "__builtin_rotateleft64", TAPE_BUILTIN_ROTL64 },
    { "__builtin_rotateright32", TAPE_BUILTIN_ROTR32 },
    { "__builtin_rotateright64", TAPE_BUILTIN_ROTR64 },
    { "__builtin_assume", TAPE_BUILTIN_ASSUME },
    { "__builtin_prefetch", TAPE_BUILTIN_PREFETCH },
    { "__atomic_add_fetch", TAPE_BUILTIN_ATOMIC_ADD_FETCH },
    { "__atomic_sub_fetch", TAPE_BUILTIN_ATOMIC_SUB_FETCH },
    { "__atomic_fetch_add", TAPE_BUILTIN_ATOMIC_FETCH_ADD },
    { "__atomic_fetch_sub", TAPE_BUILTIN_ATOMIC_FETCH_SUB },
    { "__atomic_exchange_n", TAPE_BUILTIN_ATOMIC_EXCHANGE },
    { "__atomic_compare_exchange_n", TAPE_BUILTIN_ATOMIC_COMPARE_EXCHANGE },
    { "__atomic_fetch_or", TAPE_BUILTIN_ATOMIC_FETCH_OR },
    { "__atomic_fetch_and", TAPE_BUILTIN_ATOMIC_FETCH_AND },
    { "__atomic_fetch_xor", TAPE_BUILTIN_ATOMIC_FETCH_XOR },
    { "__atomic_or_fetch", TAPE_BUILTIN_ATOMIC_OR_FETCH },
    { "__atomic_and_fetch", TAPE_BUILTIN_ATOMIC_AND_FETCH },
    { "__atomic_xor_fetch", TAPE_BUILTIN_ATOMIC_XOR_FETCH },
    { "__atomic_fetch_min", TAPE_BUILTIN_ATOMIC_FETCH_MIN },
    { "__atomic_fetch_max", TAPE_BUILTIN_ATOMIC_FETCH_MAX },
    { "__atomic_min_fetch", TAPE_BUILTIN_ATOMIC_MIN_FETCH },
    { "__atomic_max_fetch", TAPE_BUILTIN_ATOMIC_MAX_FETCH },
};

#define BUSTER_TAPE_BUILTIN_NAMES ((uint32_t)(sizeof(tape_builtin_names) / sizeof(tape_builtin_names[0])))

// Lazy builtin resolution: matches `__builtin_*`/`__atomic_*`/`__sync_*` only on first unbound reference and
// caches it in cc->bindings[ident], eliminating ~49 startup interns from tape_cc_init (#3743).
static __attribute__((noinline, cold)) bool tape_cc_resolve_builtin(TapeCC* cc, uint32_t ident)
{
    bool found = false;
    const char* const name = tape_ident_text(cc->tape->names, ident);
    const uint32_t len = tape_ident_length(cc->tape->names, ident);
    if (len >= 12u && name[0] == '_' && name[1] == '_')
    {
        for (uint32_t i = 0; i < BUSTER_TAPE_BUILTIN_NAMES && !found; i += 1)
        {
            if (strlen(tape_builtin_names[i].text) == len && memcmp(tape_builtin_names[i].text, name, len) == 0)
            {
#if BUSTER_TAPE_CACHE
                if (__builtin_expect(cc->lane_cache != NULL && cc->bindings[ident].kind == TAPE_VALUE_NONE, 0))
                {
                    tape_cc_mark_bind_dirty(cc, ident);
                }
#endif
                cc->bindings[ident] = (TapeValue){ .type = BUSTER_TAPE_T_UNSUPPORTED, .kind = TAPE_VALUE_BUILTIN, .imm = tape_builtin_names[i].builtin };
                found = true;
            }
        }
    }
    return found;
}

// The builtins bound where they are first named, and every builtin call's marks (#3817).
#include "buster/compiler/c_tape_builtins.c"
// ---------------------------------------------------------------------------------------------------------------------
// Code that isn't kept. Its bytes go to the scratch span, its relocations nowhere, and the registers and values of
// the kept code come back as they were.

static __attribute__((noinline, cold)) void tape_cc_const_skipped(TapeCC* cc, const TapeValue* v);

static void tape_cc_dead_enter(TapeCC* cc)
{
    if (cc->dead == 0)
    {
        cc->live_cp = cc->cp;
        cc->live_gp = cc->gp_free;
        cc->live_xmm = cc->xmm_free;
        cc->cp = cc->compiled->scratch;
    }
    cc->dead += 1;
}

static void tape_cc_dead_leave(TapeCC* cc)
{
    cc->dead -= 1;
    if (cc->dead == 0)
    {
        cc->cp = cc->live_cp;
        cc->gp_free = cc->live_gp;
        cc->xmm_free = cc->live_xmm;
    }
}

// Past half of the scratch span an expression of dead code gives up (each of its operators checks).
static inline void tape_cc_dead_check(TapeCC* cc)
{
    if (cc->dead != 0 && cc->cp > cc->compiled->scratch + BUSTER_TAPE_SCRATCH_MAX / 2u)
    {
        tape_cc_bail(cc, "an unevaluated expression too large for the path");
        cc->cp = cc->compiled->scratch;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Hints (#4207). __builtin_assume's operand and __builtin_expect's second argument are read as code that isn't kept
// (clang emits nothing for the one where it has an effect, and folds the whole call where the other's first argument
// is a constant), and the diagnostics take them as evaluated (TapeCC.hinted). An effect there leaves
// (tape_cc_hint_effect). __builtin_assume's operand opens at its name, which its `(` follows; __builtin_expect's second
// argument at the comma after the first: its name lowers TapeCC.argument_limit to its own place on the value stack,
// so that a call's comma past it looks (tape_cc_argument_watch), and no other comma pays.

// A hint's name on the value stack (a TAPE_VALUE_BUILTIN, no other of whose flags is read) whose operand is open.
#define BUSTER_TAPE_VALUE_HINT 0x01u

static void tape_cc_hint_open(TapeCC* cc, TapeValue* callee, uint32_t expect)
{
    callee->flags |= BUSTER_TAPE_VALUE_HINT;
    tape_cc_dead_enter(cc);
    cc->hinted += 1;
    cc->expected += expect;
    cc->hint_volatiles = BUSTER_TAPE_TYPE_VOLATILES;
}

// A hint's name as an operand. `called`: its `(` follows.
static __attribute__((noinline, cold)) void tape_cc_hint_name(TapeCC* cc, TapeValue* v, bool called)
{
    if (!called)
    {
        tape_cc_bail(cc, "a hint's builtin that isn't called");
    }
    else if (v->imm == TAPE_BUILTIN_ASSUME)
    {
        tape_cc_hint_open(cc, v, 0);
    }
    else if (v < cc->argument_limit)
    {
        cc->argument_limit = v;
    }
}

// A call's comma at or past TapeCC.argument_limit: the value stack is full, or a __builtin_expect's first argument
// is read and its second one opens. The limit is then the lowest place of a __builtin_expect still waiting for its
// comma. Whether the stack is full.
static __attribute__((noinline, cold)) bool tape_cc_argument_watch(TapeCC* cc)
{
    TapeValue* const end = cc->values + BUSTER_TAPE_VALUE_STACK - 8u;
    const bool full = cc->vtop >= end;
    if (full)
    {
        tape_cc_bail(cc, "an expression with too many operands for the path");
    }
    else
    {
        TapeValue* const callee = cc->values + cc->otop->a;
        if (callee + 1 == cc->vtop && callee->kind == TAPE_VALUE_BUILTIN && callee->imm == TAPE_BUILTIN_EXPECT && (callee->flags & BUSTER_TAPE_VALUE_HINT) == 0)
        {
            tape_cc_hint_open(cc, callee, 1);
        }
        TapeValue* limit = end;
        for (const TapeOp* op = cc->otop; op > cc->ops; op -= 1)
        {
            if (op->kind == TAPE_OP_CALL)
            {
                TapeValue* const waiting = cc->values + op->a;
                if (waiting < limit && waiting->kind == TAPE_VALUE_BUILTIN && waiting->imm == TAPE_BUILTIN_EXPECT && (waiting->flags & BUSTER_TAPE_VALUE_HINT) == 0)
                {
                    limit = waiting;
                }
            }
        }
        cc->argument_limit = limit;
    }
    return full;
}

// A hint's call: its operand, read where its code isn't kept, is checked and dropped there, and the code is kept again.
static __attribute__((noinline, cold)) void tape_cc_hint_close(TapeCC* cc, TapeValue* callee, TapeValue* args, uint32_t argc)
{
    const uint32_t expect = (uint32_t)(callee->imm == TAPE_BUILTIN_EXPECT);
    if (expect == 0 && (argc != 1u || !tape_class_in(tape_cc_decay(cc, args), BUSTER_TAPE_CLASSES_SCALAR)))
    {
        tape_cc_bail(cc, "__builtin_assume of a value that isn't scalar");
    }
    // (__builtin_expect's expected value is a long too, #4332.)
    if (expect != 0 && argc == 2u)
    {
        const uint32_t cls = tape_cc_decay(cc, args + 1);
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR) || cls == TAPE_CLASS_PTR)
        {
            tape_cc_bail(cc, "__builtin_expect of a value that isn't arithmetic");
        }
        else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
        {
            // Its long conversion of a floating constant is clang's -Wliteral-conversion (#4744).
            tape_cc_bail_warning(cc, "a floating constant passed to __builtin_expect (-Wliteral-conversion)");
        }
    }
    for (uint32_t i = expect; i < argc; i += 1)
    {
        tape_cc_discard(cc, args + i);
        args[i].kind = TAPE_VALUE_VOID;
    }
    callee->flags = 0;
    tape_cc_dead_leave(cc);
    cc->hinted -= 1;
    cc->expected -= expect;
    cc->hint_volatiles = cc->hinted != 0 ? BUSTER_TAPE_TYPE_VOLATILES : 0u;
}

static void tape_cc_hint_effect(TapeCC* cc);

// A call in code that isn't kept: past half of the scratch span the expression gives up (tape_cc_dead_check), and in
// a hint's operand a call of a function that is neither const nor pure is an effect (a builtin's counts as one).
static __attribute__((noinline, cold)) void tape_cc_dead_call(TapeCC* cc, const TapeValue* callee, uint32_t calls)
{
    tape_cc_dead_check(cc);
    if (cc->hinted != 0 && (calls & BUSTER_TAPE_CALL_PURE) == 0 && (callee->flags & BUSTER_TAPE_VALUE_HINT) == 0)
    {
        tape_cc_hint_effect(cc);
    }
    else if (cc->hinted != 0 && callee->kind == TAPE_VALUE_GLOBAL)
    {
        // A pure call there, whose code isn't kept: a link's unit keeps the function the full pipeline calls.
        tape_cc_keep_symbol(cc, callee->sym);
    }
}

// Before code that runs on one path only (the right operand of && or ||, a conditional's arms): the values under
// it leave their registers now, on every path, since a spill made inside that code would be made on its path alone.
static inline void tape_cc_spill_before_branch(TapeCC* cc)
{
    if (__builtin_expect(cc->gp_free != BUSTER_TAPE_GP_TEMPS || cc->xmm_free != BUSTER_TAPE_XMM_TEMPS, 0) && cc->vtop > cc->values + 1)
    {
        bool held = false;
        for (const TapeValue* v = cc->values + 1; v < cc->vtop && !held; v += 1)
        {
            held = ((BUSTER_TAPE_KINDS_GP >> v->kind) & 1u) != 0 || v->kind == TAPE_VALUE_XMM;
        }
        if (held)
        {
            // The spills are code for every path: a condition on top whose jumps wait is made a value first.
            if (cc->vtop->kind == TAPE_VALUE_FLAGS && (cc->vtop->true_list != 0 || cc->vtop->false_list != 0))
            {
                tape_cc_flags_to_reg(cc, cc->vtop);
            }
            tape_cc_spill_all(cc, cc->values + 1, cc->vtop - 1);
        }
    }
}

// An operator that finds either stack full (#4485): the unit leaves, the operator is dropped, and so is the value
// above the value stack's limit, which the dropped operator would have consumed. A bail doesn't stop the expression,
// whose operands go on being pushed unchecked (tape_expr_push_ident), so this keeps the value stack at most one past
// the limit, under the margin a reduction's scratch slots take; a dropped operand leaves no operator without its own.
// The value is discarded, not just popped: an element's address left in a register would hold it for good, and with
// every temporary held the allocator would hand out one a pending operand has.
static __attribute__((noinline, cold)) void tape_cc_push_op_full(TapeCC* cc)
{
    TapeValue* const limit = cc->values + BUSTER_TAPE_VALUE_STACK - 8u;
    if (cc->vtop >= limit)
    {
        tape_cc_bail(cc, "an expression with too many operands for the path");
        BUSTER_TAPE_STREAM_DISCARD(cc, cc->vtop);
        tape_cc_discard(cc, cc->vtop);
        cc->vtop -= 1;
    }
    else
    {
        tape_cc_bail(cc, "an expression nested too deep for the path");
    }
}

static inline void tape_cc_push_op(TapeCC* cc, TapeOp op)
{
    // The operand after an operator, or an expression's first, starts with no operation of its own (#3820).
    cc->last = 0;
    TapeOp* const top = cc->otop + 1;
    // The operand an operator waits for comes next: the value stack must have room for it and a reduction's scratch.
    if (__builtin_expect(top >= cc->ops + BUSTER_TAPE_OP_STACK - 1u || cc->vtop >= cc->values + BUSTER_TAPE_VALUE_STACK - 8u, 0))
    {
        tape_cc_push_op_full(cc);
    }
    else
    {
        *top = op;
        cc->otop = top;
        BUSTER_TAPE_STREAM_OPERATOR(cc, top);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Assignments.

// The value of the object at `place`, loaded into a register of its own at `out` (the next stack slot): the
// place keeps its registers. Returns the loaded value's class.
static uint32_t tape_cc_load_copy(TapeCC* cc, TapeValue* place, TapeValue* out)
{
    uint32_t cls = tape_cc_class(cc, place->type);
    tape_cc_ready(cc, place);
    if (tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
    {
        const uint32_t reg = tape_cc_gp_alloc(cc);
        tape_cc_ready(cc, place);
        tape_x_rm(cc, tape_x_load_ops[cls], reg, place, 0);
        *out = (TapeValue){ .type = place->type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
    {
        const uint32_t reg = tape_cc_xmm_alloc(cc);
        tape_x_rm(cc, tape_x_load_ops[cls], reg, place, 0);
        *out = (TapeValue){ .type = place->type, .kind = TAPE_VALUE_XMM, .reg = (uint8_t)reg };
    }
    else if ((tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128) || cls == TAPE_CLASS_F128) && (place->kind == TAPE_VALUE_LOCAL || place->kind == TAPE_VALUE_GLOBAL))
    {
        // A 128-bit object is its own value: the operators copy it before they change anything.
        *out = *place;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128) || cls == TAPE_CLASS_F128)
    {
        // One reached through registers, which the place keeps: a copy of it in the frame (#4246).
        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
        *out = (TapeValue){ .type = place->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        tape_cc_copy_record(cc, out, place, 16);
    }
    else if (cls == TAPE_CLASS_F80 && (place->kind == TAPE_VALUE_LOCAL || place->kind == TAPE_VALUE_GLOBAL))
    {
        // So is a long double object: an operator reads it and makes its result elsewhere.
        *out = *place;
    }
    else if (cls == TAPE_CLASS_F80)
    {
        // One reached through registers, which the place keeps: a copy of it in the frame.
        tape_x_rm(cc, 0xdb, 5, place, 0);
        tape_cc_f80_pop_temp(cc, out);
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX) && (place->kind == TAPE_VALUE_LOCAL || place->kind == TAPE_VALUE_GLOBAL))
    {
        *out = *place;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX))
    {
        const uint32_t size = tape_class_sizes[cls];
        const int32_t slot = tape_cc_temp_slot(cc, size, size >> 1);
        TapeValue copy = { .type = place->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        tape_cc_copy_record(cc, &copy, place, size);
        *out = copy;
    }
    else if (cls == TAPE_CLASS_BITFIELD)
    {
        // The unit's address in a register of its own, loaded through it.
        const uint32_t reg = tape_cc_gp_alloc(cc);
        tape_cc_ready(cc, place);
        tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, reg, place, 0);
        *out = (TapeValue){ .type = place->type, .kind = TAPE_VALUE_IND, .reg = (uint8_t)reg };
        tape_cc_bitfield_load(cc, out);
        cls = tape_cc_class(cc, out->type);
    }
    else if (cls == TAPE_CLASS_RECORD && cc->types[place->type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_VECTOR)
    {
        // A vector's value (#4252): a copy of it in the frame, which the operator reads (c_tape_vector.c).
        const uint32_t size = tape_cc_size(cc, place->type);
        *out = (TapeValue){ .type = tape_cc_unqualified(place->type), .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = tape_cc_temp_slot(cc, size, 16) };
        TapeValue source = *place;
        tape_cc_copy_record(cc, out, &source, size);
    }
    else
    {
        tape_cc_bail(cc, "a compound assignment to an object that isn't scalar");
        *out = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
        cls = TAPE_CLASS_I32;
    }
    return cls;
}

// The handle's bit of its own const at each pointer depth: the base's for an object that isn't a pointer, the
// pointer's own at depths 1 and 2, none above (tape_cc_qualify leaves): one load and one test, as the base's alone took.
static const uint32_t tape_cc_own_const_bits[8] = { BUSTER_TAPE_TYPE_CONST, BUSTER_TAPE_TYPE_CONST << 2, BUSTER_TAPE_TYPE_CONST << 4, 0, 0, 0, 0, 0 };

// An assignment, ++ or -- of a const object: clang's error (#3820). The handle's own const at the place's depth says
// it (a const record's members and a const array's elements have it too; `char *const *argv`'s elements, an array of
// pointers const themselves and a member that is one, the pointer's own); where the handle can't, a parameter's
// `a[const 2]`, the place's flag does (BUSTER_TAPE_VALUE_OWN_CONST: only an object has it, and a value that isn't one
// can't be assigned). A record that is no object (BUSTER_TAPE_VALUE_TEMPORARY) is found by the same test.
static inline void tape_cc_const_place_check(TapeCC* cc, const TapeValue* place)
{
    const uint32_t marked = (uint32_t)((place->flags & (BUSTER_TAPE_VALUE_OWN_CONST | BUSTER_TAPE_VALUE_TEMPORARY)) != 0);
    if (__builtin_expect((uint32_t)((place->type & tape_cc_own_const_bits[place->type & BUSTER_TAPE_TYPE_DEPTH]) != 0) | marked, 0))
    {
        const bool temporary = (place->flags & BUSTER_TAPE_VALUE_TEMPORARY) != 0 && ((BUSTER_TAPE_KINDS_MEMORY >> place->kind) & 1u) != 0;
        tape_cc_bail(cc, temporary ? "an assignment to something that isn't an object" : "an assignment, ++ or -- of a const object");
    }
}

// An effect in a hint's operand, whose code isn't kept (#4207): clang drops __builtin_assume's operand then, and says
// so (-Wassume); __builtin_expect's second argument runs where clang can't fold the first, which the path doesn't
// follow (a const local's value, an address compared), so the unit leaves.
static __attribute__((noinline, cold)) void tape_cc_hint_effect(TapeCC* cc)
{
    if (cc->expected != 0)
    {
        tape_cc_bail(cc, "an effect in __builtin_expect's second argument");
    }
    else
    {
        tape_cc_bail_warning(cc, "an effect in __builtin_assume's operand, which clang ignores (-Wassume)");
    }
}

// An assignment, ++ or -- in an operand that isn't evaluated: -Wunevaluated-expression's (#3820); in a hint's, the
// hint's (tape_cc_hint_effect). Clang says nothing of one in typeof's operand (#4249); one with a sizeof's around it
// too leaves, wider than clang, which questions only a sizeof's own operand.
// One in a constant expression (a static initializer's, an array's size, a case's, a static assertion's) is no constant
// (#4714): clang's error, which its value folded to a constant would hide. (__builtin_constant_p's argument may hold one.)
static __attribute__((noinline, cold)) void tape_cc_effect_found(TapeCC* cc)
{
    if (cc->unevaluated != 0)
    {
        if (cc->unevaluated != cc->typeof_unevaluated)
        {
            tape_cc_bail(cc, "an effect in an operand that isn't evaluated (-Wunevaluated-expression)");
        }
    }
    else if (cc->hinted != 0)
    {
        tape_cc_hint_effect(cc);
    }
    else if (cc->constant_p == 0)
    {
        tape_cc_bail(cc, "an assignment, ++ or -- in a constant expression");
    }
}

static inline void tape_cc_effect_check(TapeCC* cc)
{
    if (__builtin_expect((cc->unevaluated | cc->hinted | cc->constant) != 0, 0))
    {
        tape_cc_effect_found(cc);
    }
}

// A volatile assignment's result is the converted value written, not another read of the destination (#4280).
// Ordinary scalars keep that value in a register (or as an immediate). A bit-field and the values represented in
// memory keep a private, unqualified temporary, so their later use cannot reread the volatile object either.
static __attribute__((noinline, cold)) void tape_cc_store_volatile_result(TapeCC* cc, TapeValue* place, TapeValue* value)
{
    const uint32_t type = tape_cc_unqualified(place->type);
    const uint32_t to = tape_cc_class(cc, type);
    if (tape_class_in(to, BUSTER_TAPE_CLASSES_SCALAR))
    {
        const uint32_t from = tape_cc_decay(cc, value);
        tape_cc_convert(cc, value, from, type);
        if (value->kind != TAPE_VALUE_IMM)
        {
            if (tape_class_in(to, BUSTER_TAPE_CLASSES_GP))
            {
                tape_cc_to_reg(cc, value, to);
            }
            else
            {
                tape_cc_to_xmm(cc, value, to);
            }
        }
        tape_cc_store_classes(cc, place, value, to, to);
        tape_cc_release(cc, place);
        *place = *value;
        // The store consumed the value's register; the expression now owns it instead.
        if (place->kind == TAPE_VALUE_REG)
        {
            cc->gp_free &= ~(1u << place->reg);
        }
        else if (place->kind == TAPE_VALUE_XMM)
        {
            cc->xmm_free &= ~(1u << place->reg);
        }
    }
    else
    {
        const uint32_t size = tape_cc_size(cc, type);
        const uint32_t align = tape_cc_align(cc, type);
        TapeValue result = {
            .type = type,
            .kind = TAPE_VALUE_LOCAL,
            .reg = TAPE_RBP,
            .flags = BUSTER_TAPE_VALUE_TEMPORARY,
            .disp = tape_cc_temp_slot(cc, size, align),
        };
        if (to == TAPE_CLASS_BITFIELD)
        {
            // Its other bits belong only to this temporary, and must be defined before the field's masked store.
            tape_cc_zero(cc, &result, size);
        }
        tape_cc_store(cc, &result, value);
        *value = result;
        if (tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128))
        {
            // A volatile 128-bit integer is two 8-byte accesses, as its load is; an ordinary record copy may use
            // one vector access, which would change the width of the observable stores.
            tape_cc_ready(cc, place);
            TapeValue high = *place;
            high.disp += 8;
            tape_cc_wide_half_load(cc, TAPE_R11, &result, false);
            tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, place, 0);
            tape_cc_wide_half_load(cc, TAPE_R11, &result, true);
            tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, &high, 0);
        }
        else
        {
            tape_cc_store(cc, place, value);
        }
        tape_cc_release(cc, place);
        *place = result;
    }
}

// place op= value, for the operator `token` (TAPE_STAR to TAPE_PIPE). The place is vtop[-1], the value vtop[0];
// an ordinary place stays as the result; a volatile one's converted value is kept separately.
static void tape_cc_compound(TapeCC* cc, uint32_t token)
{
    TapeValue* const place = cc->vtop - 1;
    TapeValue* const value = cc->vtop;
    const uint32_t pc = tape_cc_class(cc, place->type);
    if (value->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, value);
    }
    uint32_t vc = tape_cc_decay(cc, value);
    // A compound shift of a char, a short or a _Bool by its own width or more, below an int's (#4730): clang compares the
    // count with the left operand's type, the operation's own check with the promoted one's.
    if (__builtin_expect((token == TAPE_SHL || token == TAPE_SHR) && value->kind == TAPE_VALUE_IMM && tape_class_in(pc, BUSTER_TAPE_CLASSES_NARROW), 0) &&
        (uint64_t)value->imm >= tape_class_sizes[pc] * 8u && tape_cc_diagnosed(cc))
    {
        tape_cc_bail(cc, "a compound shift of a narrower object by its width or more (-Wshift-count-overflow)");
    }
    tape_cc_ready(cc, place);
    const bool keep_value = (tape_cc_own_qualifiers(place->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0;
    const bool in_place = !keep_value && ((BUSTER_TAPE_KINDS_MEMORY >> place->kind) & 1u) != 0 && tape_class_in(vc, BUSTER_TAPE_CLASSES_INTEGER) &&
                          ((tape_class_in(pc, BUSTER_TAPE_CLASSES_INTEGER) && pc != TAPE_CLASS_BOOL && (token == TAPE_PLUS || token == TAPE_MINUS || token == TAPE_AMP || token == TAPE_CARET || token == TAPE_PIPE)) ||
                           (pc == TAPE_CLASS_PTR && (token == TAPE_PLUS || token == TAPE_MINUS) &&
                            !__builtin_expect(tape_cc_is_variable(cc, tape_cc_pointee(cc, place->type)) && tape_cc_vla_diff_pointee(cc, place->type), 0)));
    if (in_place)
    {
        // The operation on the object itself: its low bytes are the same as the wide computation's.
        const uint32_t size = tape_class_sizes[pc];
        const uint32_t alu = tape_alu_of_token[token];
        const int64_t scale = pc == TAPE_CLASS_PTR ? tape_cc_pointer_step(cc, place->type) : 1;
        if (__builtin_expect(pc == TAPE_CLASS_PTR && value->kind == TAPE_VALUE_IMM && value->imm != (int64_t)(int32_t)value->imm, 0))
        {
            // `p += i`, `p -= i` past the last possible element (#4526, tape_cc_bounds_step), which a 32-bit step never is.
            tape_cc_bounds_step(cc, value, vc, token == TAPE_MINUS, (uint64_t)scale, NULL);
        }
        if (value->kind == TAPE_VALUE_IMM && value->imm * scale == (int64_t)(int32_t)(value->imm * scale))
        {
            tape_x_alu_mi(cc, alu, place, (int32_t)(value->imm * scale), size);
        }
        else
        {
            if (tape_class_sizes[vc] < size)
            {
                tape_cc_convert(cc, value, vc, tape_class_in(vc, BUSTER_TAPE_CLASSES_SIGNED) || tape_class_in(vc, BUSTER_TAPE_CLASSES_NARROW) ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG);
                vc = TAPE_CLASS_I64;
            }
            tape_cc_to_reg(cc, value, vc);
            tape_cc_ready(cc, place);
            if (scale != 1)
            {
                const bool small = scale == (int64_t)(int8_t)scale;
                tape_x_rr(cc, (small ? 0x6bu : 0x69u) | BUSTER_TAPE_X_W, value->reg, value->reg);
                const int32_t factor = (int32_t)scale;
                memcpy(cc->cp, &factor, 4);
                cc->cp += small ? 1 : 4;
            }
            const uint32_t width = size == 8u ? BUSTER_TAPE_X_W : (size == 2u ? BUSTER_TAPE_X_66 : 0u);
            tape_x_rm(cc, (size == 1u ? ((alu << 3) | BUSTER_TAPE_X_BYTE) : ((alu << 3) | 1u)) | width, value->reg, place, 0);
            cc->gp_free |= 1u << value->reg;
        }
    }
    else
    {
        // The general way: the object's value in a register of its own, the operator, the store. A pointer takes only
        // an integer, added or subtracted: `p -= q` is clang's error (#3820); a 128-bit one is an index too (#4205). A
        // pointer is no other object's operand but a _Bool's, which takes the sum's truth: `x += p` is clang's error.
        const bool pointer_place = pc == TAPE_CLASS_PTR;
        if (__builtin_expect((uint32_t)pointer_place | (uint32_t)(vc == TAPE_CLASS_PTR), 0) &&
            (pointer_place ? !(tape_class_in(vc, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) && (token == TAPE_PLUS || token == TAPE_MINUS)) : pc != TAPE_CLASS_BOOL))
        {
            tape_cc_bail(cc, "a compound assignment to a pointer of an operand it doesn't take, or of a pointer to an object that is neither a pointer nor a _Bool");
        }
        TapeValue* const current = cc->vtop;
        TapeValue* const operand = cc->vtop + 1;
        *operand = *value;
        cc->vtop = operand;
        if (__builtin_expect(cc->fma_fuse != 0, 0))
        {
            // (The product to fuse taken back before the object's load, #4451.)
            tape_cc_fma_take(cc);
        }
        (void)tape_cc_load_copy(cc, place, current);
        if (__builtin_expect((cc->bindings[BUSTER_TAPE_FP_SLOT].imm & BUSTER_TAPE_FP_EVAL) != 0, 0))
        {
            tape_cc_binary_held(cc, token, current, operand);
        }
        else
        {
            tape_cc_binary(cc, token, current, operand);
        }
        cc->vtop = current;
        if (keep_value)
        {
            tape_cc_store_volatile_result(cc, place, current);
        }
        else
        {
            tape_cc_store(cc, place, current);
        }
    }
    cc->vtop = place;
}

// place = value. The place is vtop[-1], the value vtop[0]; the result replaces the place. An effect, unless a
// declaration initializes its object (#3820). `before` is what made the value (TapeCC.last), for its conversion's check.
// A modification for -Wunsequenced's count unless a declaration's (c_tape_sequence.c).
static void tape_cc_assign(TapeCC* cc, uint32_t token, uint32_t before, uint32_t declaration)
{
    if (declaration == 0)
    {
        tape_cc_effect_check(cc);
    }
    const uint32_t modified = (uint32_t)(declaration == 0);
    cc->seq_mods += modified;
    cc->last = BUSTER_TAPE_LAST_EFFECT | (uint32_t)(token == TAPE_ASSIGN) * (BUSTER_TAPE_LAST_ASSIGN | (before & BUSTER_TAPE_LAST_TRUTH)) |
               modified * BUSTER_TAPE_LAST_MODIFIED;
    if (token != TAPE_ASSIGN)
    {
        tape_cc_compound(cc, token - TAPE_STAR_ASSIGN + TAPE_STAR);
    }
    else
    {
        TapeValue* const place = cc->vtop - 1;
        TapeValue* const value = cc->vtop;
        const uint32_t to = tape_cc_class(cc, place->type);
        const uint32_t from = tape_cc_class(cc, value->type);
        const bool constant = value->kind == TAPE_VALUE_IMM && tape_class_in(to, BUSTER_TAPE_CLASSES_GP) && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER);
        // A record with a const field, however deep in its records, isn't assignable: clang's error (#3820).
        if (__builtin_expect(to == TAPE_CLASS_RECORD, 0) && declaration == 0 && (cc->types[place->type >> BUSTER_TAPE_TYPE_SHIFT].qualified & BUSTER_TAPE_RECORD_CONST_ASSIGN) != 0)
        {
            tape_cc_bail(cc, "an assignment of a record with a const member");
        }
        const int64_t imm = value->imm;
        if (BUSTER_TAPE_TYPES_DIFFER(value->type, place->type))
        {
            if (__builtin_expect(BUSTER_TAPE_CONVERSION_TARGET(from, to), 0) && BUSTER_TAPE_CONVERSION_SUSPECT(value, from, to, before))
            {
                tape_cc_conversion_check(cc, value, place->type, before, BUSTER_TAPE_GATE_EVALUATED);
            }
            if (BUSTER_TAPE_POINTERS_DIFFER(value->type, place->type, from))
            {
                tape_cc_qualifier_check(cc, value, place->type);
            }
            else if (BUSTER_TAPE_ENUMS_DIFFER(value->type, place->type))
            {
                tape_cc_enum_conversion(cc, value->type, place->type);
            }
        }
        if (__builtin_expect((tape_cc_own_qualifiers(place->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0, 0))
        {
            tape_cc_store_volatile_result(cc, place, value);
        }
        else
        {
            tape_cc_store_classes(cc, place, value, to, from);
            // (A record's assignment's value is no object, #3820.)
            place->flags |= (uint8_t)((uint32_t)(to == TAPE_CLASS_RECORD) * BUSTER_TAPE_VALUE_TEMPORARY | BUSTER_TAPE_WRITTEN_MARK(place->type));
            if (constant)
            {
                // The assignment's value is the constant, as the object's type holds it: no reading back.
                tape_cc_release(cc, place);
                place->kind = TAPE_VALUE_IMM;
                place->index = 0;
                place->flags = 0;
                place->imm = tape_imm_normalize(tape_cc_class(cc, place->type), imm);
            }
        }
        cc->vtop = place;
    }
}

// ++ or -- of something tape_cc_incdec's own cases don't take: a long double object (c_tape_f80.c), a 128-bit one
// (c_tape_i128.c), or nothing the
// path increments. Out of line and cold: tape_cc_incdec is inlined into the expression loop, where one more branch
// of its own cost sqlite3.c's compile 345 K instructions, and this call, not marked cold, 400 K of that loop's
// register moves once the loop had the RAD Debugger's frames too (#3743).
static void tape_cc_wide_postfix(TapeCC* cc, uint32_t token);
static __attribute__((noinline, cold)) void tape_cc_incdec_other(TapeCC* cc, uint32_t token, bool postfix, bool used)
{
    TapeValue* const place = cc->vtop;
    const uint32_t cls = tape_cc_class(cc, place->type);
    if (((BUSTER_TAPE_KINDS_MEMORY >> place->kind) & 1u) == 0 || !(cls == TAPE_CLASS_F80 || cls == TAPE_CLASS_F128 || tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128)))
    {
        tape_cc_bail(cc, "++ or -- of something that isn't a scalar object");
    }
    else if (postfix && used)
    {
        if (cls == TAPE_CLASS_F80)
        {
            tape_cc_f80_postfix(cc, token);
        }
        else
        {
            tape_cc_wide_postfix(cc, token);
        }
    }
    else
    {
        // A long double's or a 128-bit integer's place += 1; the result is the object.
        TapeValue* const one = cc->vtop + 1;
        cc->vtop = one;
        *one = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = 1 };
        tape_cc_compound(cc, token == TAPE_INC ? TAPE_PLUS : TAPE_MINUS);
    }
}

// A float's or a double's postfix ++ or -- whose value is used (tape_cc_incdec): `sum`, a copy of the old value in a
// register of its own, plus or minus `one`. Under #pragma clang fp eval_method the operation keeps the object's type
// (tape_cc_binary_held).
static __attribute__((noinline)) void tape_cc_postfix_float(TapeCC* cc, uint32_t token, const TapeValue* old, TapeValue* sum, TapeValue* one)
{
    const uint32_t reg = tape_cc_xmm_alloc(cc);
    tape_x_rr(cc, 0x28 | BUSTER_TAPE_X_0F, reg, old->reg);
    *sum = *old;
    sum->reg = (uint8_t)reg;
    *one = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = 1 };
    if (__builtin_expect((cc->bindings[BUSTER_TAPE_FP_SLOT].imm & BUSTER_TAPE_FP_EVAL) != 0, 0))
    {
        tape_cc_binary_held(cc, token == TAPE_INC ? TAPE_PLUS : TAPE_MINUS, sum, one);
    }
    else
    {
        tape_cc_binary(cc, token == TAPE_INC ? TAPE_PLUS : TAPE_MINUS, sum, one);
    }
}

// ++ or -- of the object on top. `postfix` with `used`: the value is the old one, kept in a register. An effect (#3820),
// and a modification for -Wunsequenced's count (c_tape_sequence.c).
static void tape_cc_incdec(TapeCC* cc, uint32_t token, bool postfix, bool used)
{
    BUSTER_TAPE_STREAM_INCDEC(cc, token, postfix);
    tape_cc_effect_check(cc);
    tape_cc_const_place_check(cc, cc->vtop);
    cc->seq_mods += 1;
    cc->last = BUSTER_TAPE_LAST_EFFECT | BUSTER_TAPE_LAST_MODIFIED;
    TapeValue* const place = cc->vtop;
    const uint32_t cls = tape_cc_class(cc, place->type);
    tape_cc_ready(cc, place);
    if (((BUSTER_TAPE_KINDS_MEMORY >> place->kind) & 1u) == 0 || !(tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR) || cls == TAPE_CLASS_BITFIELD))
    {
        tape_cc_incdec_other(cc, token, postfix, used);
    }
    else if (postfix && used)
    {
        // old = place; place = old + 1; the result is old.
        TapeValue* const old = cc->vtop + 1;
        cc->vtop = old;
        const uint32_t old_class = tape_cc_load_copy(cc, place, old);
        // A second copy to add to: the first is the result.
        TapeValue* const sum = cc->vtop + 1;
        TapeValue* const one = cc->vtop + 2;
        cc->vtop = one;
        if (old->kind == TAPE_VALUE_XMM)
        {
            tape_cc_postfix_float(cc, token, old, sum, one);
        }
        else
        {
            const uint32_t reg = tape_cc_gp_alloc(cc);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, reg, old->reg);
            *sum = *old;
            sum->reg = (uint8_t)reg;
            *one = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = 1 };
            tape_cc_binary(cc, token == TAPE_INC ? TAPE_PLUS : TAPE_MINUS, sum, one);
        }
        cc->vtop = sum;
        tape_cc_store(cc, place, sum);
        tape_cc_release(cc, place);
        *place = *old;
        // (The old value is no object: its type is unqualified, #4683.)
        place->type = tape_cc_unqualified(tape_class_in(old_class, BUSTER_TAPE_CLASSES_NARROW) ? place->type : old->type);
        cc->vtop = place;
    }
    else
    {
        // place += 1; the result is the object.
        TapeValue* const one = cc->vtop + 1;
        cc->vtop = one;
        *one = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = 1 };
        tape_cc_compound(cc, token == TAPE_INC ? TAPE_PLUS : TAPE_MINUS);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Calls.

#define BUSTER_TAPE_CALL_ARGS 64u

// An argument's bit among its call's made zeros (TapeOp.flags, and TapeOp.token above it: a call has no token of its
// own; tape_cc_call): the first fifteen's own, the sixteenth the rest's, so the first stack arguments keep theirs too.
// Without a branch, which the compile's count would count at every argument (tools/ci/compile-count.sh).
#define BUSTER_TAPE_ARGUMENT_BIT(i) ((i) - (((i) - 15u) & (0u - (uint32_t)((i) > 15u))))
// A call's marks, the 16 bits of its flags and token.
#define BUSTER_TAPE_CALL_MARKS(op) ((uint32_t)(op)->flags | ((uint32_t)(op)->token << 8))
// The bit is also an argument's that is a bit pattern (BUSTER_TAPE_LAST_BIT_PATTERN), never 0: argument `i`'s shape
// for its conversion check, `v` its value. (The sixteenth bit is the rest's together, so a pattern there says nothing.)
#define BUSTER_TAPE_ARGUMENT_SHAPE(made_zeros, i, v)                                                                    \
    (((made_zeros) >> BUSTER_TAPE_ARGUMENT_BIT(i)) & 1u) * ((v)->imm == 0 ? BUSTER_TAPE_LAST_CAST : (i) < 15u ? BUSTER_TAPE_LAST_BIT_PATTERN : 0u)
// An argument's bit, for its value `v` and shape `last`: a 0 an operation made, or a bit pattern.
#define BUSTER_TAPE_ARGUMENT_MARK(v, last) \
    ((uint32_t)((v)->kind == TAPE_VALUE_IMM) & ((((uint32_t)((v)->imm == 0) & (uint32_t)((last) != 0)) | (uint32_t)(((last) & BUSTER_TAPE_LAST_BIT_PATTERN) != 0))))

// An argument whose truth clang knows by its shape (a shift of constants, a conditional of nonzero constants), as its
// comma or the call's parenthesis ends it: clang's -Wtautological-constant-compare where its parameter is a _Bool
// (#4730: `take(1 << 2)`). The call's marks keep no shape but a 0's and a bit pattern's, so the parameter is read here.
static __attribute__((noinline, cold)) void tape_cc_truth_argument(TapeCC* cc, const TapeValue* callee, uint32_t argument)
{
    uint32_t function_type = callee->type;
    function_type -= (uint32_t)(tape_cc_class(cc, function_type) == TAPE_CLASS_PTR);
    if (tape_cc_class(cc, function_type) == TAPE_CLASS_FUNCTION)
    {
        const TapeType* const function = cc->types + (function_type >> BUSTER_TAPE_TYPE_SHIFT);
        if (argument < function->count && (function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) == 0 && tape_cc_class(cc, cc->params[function->first + argument]) == TAPE_CLASS_BOOL)
        {
            tape_cc_bail_warning(cc, "a truth clang knows made a _Bool: a shift of constants, a conditional of nonzero constants (-Wtautological-constant-compare)");
        }
    }
}

typedef enum TapeArgWhere
{
    TAPE_ARG_GP,               // a general register
    TAPE_ARG_XMM,              // an xmm register
    TAPE_ARG_RECORD_REGS,      // a record in one or two registers
    TAPE_ARG_VECTOR,           // a vector in a vector register (xmm, ymm or zmm)
    TAPE_ARG_STACK,            // a scalar on the stack
    TAPE_ARG_RECORD_STACK,     // a record on the stack
    TAPE_ARG_F80,              // a long double: 16 bytes of the stack, aligned to 16
    TAPE_ARG_NONE              // a record of no class: nothing (#4694)
} TapeArgWhere;

typedef struct TapeArg TapeArg;
struct TapeArg
{
    uint8_t where;             // TapeArgWhere
    uint8_t from;              // the value's class,
    uint8_t to;                // and the parameter's
    uint8_t reg;               // the register (GP or XMM); a record's first
    uint8_t reg2;              // a record's second register, 0xff for none
    uint8_t reg_classes;       // a record's: bit 0, its first register is an xmm one; bit 1, its second
    uint32_t stack;            // its offset from rsp
    uint32_t gp_mask;          // the general registers its value holds
    uint32_t xmm_mask;
};

static const uint8_t tape_arg_gp_regs[6] = { TAPE_RDI, TAPE_RSI, TAPE_RDX, TAPE_RCX, TAPE_R8, TAPE_R9 };

static inline uint32_t tape_cc_value_gp_mask(const TapeValue* v)
{
    uint32_t mask = 0;
    if (((BUSTER_TAPE_KINDS_GP >> v->kind) & 1u) != 0)
    {
        mask = 1u << v->reg;
        if (v->index != 0)
        {
            mask |= 1u << (v->index & 15u);
        }
        mask &= BUSTER_TAPE_GP_TEMPS;
    }
    return mask;
}

// A record's eightbytes' classes from its quarters: 0 none, 1 integer, 2 sse.
static inline uint32_t tape_abi_eightbyte(uint32_t abi, uint32_t which)
{
    const uint32_t low = (abi >> (which * 4u)) & 3u;
    const uint32_t high = (abi >> (which * 4u + 2u)) & 3u;
    return low == BUSTER_TAPE_ABI_INTEGER || high == BUSTER_TAPE_ABI_INTEGER ? BUSTER_TAPE_ABI_INTEGER : (low | high);
}

// A record's registers as a call passes or returns it, as clang classes it: an eightbyte of no class (an empty
// record's, unnamed bit-fields', alignment padding: #4694, #4698) takes none. Where only the second has a class it
// travels alone, in its class's next register, and the offset of its bytes, 8, is the answer; where neither has, the
// record carries nothing (both 0). A record of memory's class has none (both 0).
static inline uint32_t tape_abi_registers(uint32_t abi, uint32_t* first, uint32_t* second)
{
    const uint32_t low = abi == BUSTER_TAPE_ABI_MEMORY ? 0u : tape_abi_eightbyte(abi, 0);
    const uint32_t high = abi == BUSTER_TAPE_ABI_MEMORY ? 0u : tape_abi_eightbyte(abi, 1);
    *first = low != 0 ? low : high;
    *second = low != 0 ? high : 0u;
    return low == 0 && high != 0 ? 8u : 0u;
}

// 128-bit integers' conventions, division and shifts by a count known at run time (#4246).
#include "buster/compiler/c_tape_i128.c"
// __float128 (#4246).
#include "buster/compiler/c_tape_f128.c"
// Transparent unions' arguments, parameters and va_arg (#4243).
#include "buster/compiler/c_tape_transparent.c"

static void tape_cc_builtin(TapeCC* cc, TapeValue* callee, TapeValue* args, uint32_t argc);

// The call whose frame is on top of the operator stack: the callee at values[op->a], its arguments above it. The
// result replaces the callee.
// A function symbol's calls' marks at its first call (#3820): an external function the unit doesn't define may be one
// of the library's builtins that are const or pure (`abs`, `isalpha`), whose discarded call the full pipeline warns of
// as of an attributed one, or that don't return (`abort`, `exit`). The driver says (its feature query), once a symbol.
static __attribute__((noinline, cold)) void tape_cc_call_record(TapeCC* cc, uint32_t sym, uint32_t mark, uint32_t nonnull);

// The basic type a value's type is, without its qualifiers: TAPE_BASIC_COUNT where it isn't one.
static uint32_t tape_cc_format_basic(const TapeCC* cc, uint32_t type)
{
    // (An enum is its integer type here, and an aligned view its scalar's, #4329.)
    const uint32_t bare = tape_cc_unqualified(tape_cc_unview(cc, tape_cc_unenum(cc, type)));
    return (bare & BUSTER_TAPE_TYPE_DEPTH) == 0 && (bare >> BUSTER_TAPE_TYPE_SHIFT) < TAPE_BASIC_COUNT ? bare >> BUSTER_TAPE_TYPE_SHIFT : TAPE_BASIC_COUNT;
}

// Whether a value is a string literal, not yet decayed: an array of char in the strings' section, as an expression
// that is the literal leaves it (the format of a printf, a NaN's payload).
static bool tape_cc_string_literal(const TapeCC* cc, const TapeValue* v)
{
    return v->kind == TAPE_VALUE_GLOBAL && v->sym == cc->compiled->section_syms[TAPE_SECTION_STRINGS] && (v->type & BUSTER_TAPE_TYPE_DEPTH) == 0 &&
           tape_cc_class(cc, v->type) == TAPE_CLASS_ARRAY && tape_cc_format_basic(cc, cc->types[v->type >> BUSTER_TAPE_TYPE_SHIFT].inner) == TAPE_BASIC_CHAR;
}

// A NaN's payload string as clang's getAsInteger reads it (TryEvaluateBuiltinNaN; c_check_builtin_float.c's
// check_builtin_float_payload for the full pipeline): empty for 0, or decimal, or hexadecimal (0x, 0X), binary (0b, 0B)
// or octal (0o, or a 0 before a digit) after its prefix, every byte a digit of its base. The payload is reduced modulo
// 2^128, which keeps every format's bits below its quiet bit whole (a __float128's 111, #4252). (A few bytes once a
// constant: scalar.)
static bool tape_nan_payload(const uint8_t* text, uint32_t length, unsigned __int128* payload)
{
    uint32_t base = 10;
    uint32_t first = 0;
    bool valid = true;
    *payload = 0;
    if (length >= 2u && text[0] == '0')
    {
        const uint8_t prefix = text[1];
        if (prefix == 'x' || prefix == 'X')
        {
            base = 16;
            first = 2;
        }
        else if (prefix == 'b' || prefix == 'B')
        {
            base = 2;
            first = 2;
        }
        else if (prefix == 'o')
        {
            base = 8;
            first = 2;
        }
        else if (prefix >= '0' && prefix <= '9')
        {
            base = 8;
            first = 1;
        }
        valid = first < length;
    }
    for (uint32_t i = first; valid && i < length; i += 1)
    {
        const uint8_t byte = text[i];
        const uint8_t lower = byte | 0x20u;
        const uint32_t digit = byte >= '0' && byte <= '9' ? byte - (uint32_t)'0' : (lower >= 'a' && lower <= 'z' ? lower - (uint32_t)'a' + 10u : UINT32_MAX);
        valid = digit < base;
        *payload = *payload * base + (valid ? digit : 0u);
    }
    return valid;
}

// Whether a data argument has a type a conversion of `want` takes, as clang's -Wformat asks (#3820). `want`: 'i' an
// int (what promotes to one: a narrower integer, a _Bool, an enum), 'c' `hh`'s char (as 'i', but a short: clang names
// its type, #4725), 'l' a long, 'L' a long long, 'd' a double (a float promotes), 'D' a long double, 's' a pointer to a
// char of any signedness (an array of them), 'w' a pointer to a wchar_t (int), 'p' any pointer, 'n' a pointer to
// `basic`, not to a const one. A bit-field is read by its declared type (#4725): one declared long or long long is the
// full pipeline's -Wformat for an int's conversion whatever its width (clang's from 33 bits), and the path leaves for
// it under 'l' and 'L' too (wider).
static bool tape_cc_format_takes(const TapeCC* cc, const TapeValue* v, uint32_t want, uint32_t basic)
{
    const uint32_t cls = tape_cc_class(cc, v->type);
    const TapeType* const field = cc->types + (v->type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t declared = cls == TAPE_CLASS_BITFIELD && (v->type & BUSTER_TAPE_TYPE_DEPTH) == 0 ? tape_cc_format_basic(cc, field->inner) : TAPE_BASIC_COUNT;
    const uint32_t own = tape_cc_format_basic(cc, v->type);
    const bool long_field = declared == TAPE_BASIC_LONG || declared == TAPE_BASIC_ULONG || declared == TAPE_BASIC_LLONG || declared == TAPE_BASIC_ULLONG;
    const bool short_type = own == TAPE_BASIC_SHORT || own == TAPE_BASIC_USHORT || declared == TAPE_BASIC_SHORT || declared == TAPE_BASIC_USHORT;
    bool takes = false;
    if (want == 'i' || want == 'c')
    {
        takes = ((tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && !tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE)) || (cls == TAPE_CLASS_BITFIELD && !long_field)) &&
                (want == 'i' || !short_type);
    }
    else if (want == 'l' || want == 'L')
    {
        takes = want == 'l' ? own == TAPE_BASIC_LONG || own == TAPE_BASIC_ULONG : own == TAPE_BASIC_LLONG || own == TAPE_BASIC_ULLONG;
    }
    else if (want == 'd' || want == 'D')
    {
        takes = want == 'd' ? own == TAPE_BASIC_DOUBLE || own == TAPE_BASIC_FLOAT : own == TAPE_BASIC_LDOUBLE;
    }
    else
    {
        // A pointer's pointee, or an array's element.
        uint32_t pointee = BUSTER_TAPE_T_UNSUPPORTED;
        if ((v->type & BUSTER_TAPE_TYPE_DEPTH) != 0)
        {
            pointee = tape_cc_pointee(cc, v->type);
        }
        else if (cls == TAPE_CLASS_ARRAY)
        {
            pointee = cc->types[v->type >> BUSTER_TAPE_TYPE_SHIFT].inner;
        }
        const bool pointer = pointee != BUSTER_TAPE_T_UNSUPPORTED || cls == TAPE_CLASS_FUNCTION;
        const uint32_t pointee_basic = pointee != BUSTER_TAPE_T_UNSUPPORTED ? tape_cc_format_basic(cc, pointee) : TAPE_BASIC_COUNT;
        if (want == 'p')
        {
            takes = pointer;
        }
        else if (want == 's')
        {
            takes = pointee_basic == TAPE_BASIC_CHAR || pointee_basic == TAPE_BASIC_SCHAR || pointee_basic == TAPE_BASIC_UCHAR;
        }
        else if (want == 'w')
        {
            takes = pointee_basic == TAPE_BASIC_INT;
        }
        else
        {
            takes = pointee_basic == basic && (tape_cc_own_qualifiers(pointee) & (BUSTER_TAPE_TYPE_CONST >> 3u)) == 0;
        }
    }
    return takes;
}

// A `%c` or `%lc` argument that is a truth: a _Bool, or a bit-field declared _Bool (clang's "argument has boolean
// value", #4725).
static bool tape_cc_format_truth(const TapeCC* cc, const TapeValue* v)
{
    const uint32_t cls = tape_cc_class(cc, v->type);
    const bool field = cls == TAPE_CLASS_BITFIELD && (v->type & BUSTER_TAPE_TYPE_DEPTH) == 0;
    return cls == TAPE_CLASS_BOOL || (field && tape_cc_format_basic(cc, cc->types[v->type >> BUSTER_TAPE_TYPE_SHIFT].inner) == TAPE_BASIC_BOOL);
}

static __attribute__((cold, noinline)) uint32_t tape_cc_call_ask(TapeCC* cc, uint32_t sym);
static __attribute__((cold, noinline)) uint32_t tape_cc_format_mark_of(const TapeCC* cc, uint32_t sym);

// A conditional's first arm that is a string literal, at its colon: kept until the conditional's join, for a format's
// arms. (Conditionals nest, so the last kept is the first joined.)
static __attribute__((noinline, cold)) void tape_cc_format_arm(TapeCC* cc, const TapeValue* x, TapeOp* op)
{
    if (tape_cc_string_literal(cc, x) && cc->format_arm_top < BUSTER_TAPE_FORMAT_ARMS)
    {
        op->flags |= BUSTER_TAPE_OP_LITERAL_ARM;
        cc->format_arm_stack[cc->format_arm_top * 2u] = (uint32_t)x->disp;
        cc->format_arm_stack[cc->format_arm_top * 2u + 1u] = x->type;
        cc->format_arm_top += 1;
    }
}

// A conditional one of whose arms was a string literal, at its join (`y` its second arm, not yet decayed; `literal`
// whether the first was one): where both are literals, or one is and the other is the conditional of literals that
// joined last (its value, with no code since), the literals are the conditional's set, which tape_cc_format_joined
// gives its value. Clang reads each literal of a conditional as the format (checkFormatStringExpr), through
// parentheses and casts, and a literal arm's diagnostics where the other isn't one (a pointer, a null pointer): that
// set is BUSTER_TAPE_FORMAT_PARTIAL, which a format leaves for (#4725).
static __attribute__((noinline, cold)) void tape_cc_format_arms(TapeCC* cc, const TapeValue* y, bool literal)
{
    cc->format_arm_top -= (uint32_t)(literal && cc->format_arm_top != 0);
    const uint32_t* const first = cc->format_arm_stack + cc->format_arm_top * 2u;
    const bool set = y->kind == TAPE_VALUE_REG && cc->format_set_count != 0 && cc->format_set_index == (uint32_t)(y - cc->values) && cc->format_set_here == tape_cc_here(cc);
    uint32_t count = set ? cc->format_set_count : 0u;
    if (!set && tape_cc_string_literal(cc, y))
    {
        cc->format_set[0] = (uint32_t)y->disp;
        cc->format_set[1] = y->type;
        count = 1;
    }
    if (literal && count != 0 && count < BUSTER_TAPE_FORMAT_ARMS)
    {
        cc->format_set[count * 2u] = first[0];
        cc->format_set[count * 2u + 1u] = first[1];
        count += 1;
    }
    else
    {
        count = literal || count != 0 ? BUSTER_TAPE_FORMAT_PARTIAL : 0u;
    }
    cc->format_set_count = count;
    cc->format_set_here = UINT32_MAX;
}

// A conditional's integer arms that its other arm's float or double type takes (#4726): the second arm's constant
// (`y`, of class `cy`) and the first's summary (`arms`, its constant's when it was one) checked as conversions to
// `type`, as an assignment's are.
static __attribute__((noinline, cold)) void tape_cc_arms_float_check(TapeCC* cc, const TapeValue* y, uint32_t cy, uint32_t arms, uint32_t type)
{
    if (y->kind == TAPE_VALUE_IMM && !tape_class_in(cy, BUSTER_TAPE_CLASSES_FLOAT))
    {
        tape_cc_conversion_check(cc, y, type, 0u, BUSTER_TAPE_GATE_EVALUATED);
    }
    if ((arms & BUSTER_TAPE_VALUE_ARMS) != 0)
    {
        const TapeValue first = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_REG, .flags = (uint8_t)arms };
        tape_cc_conversion_check(cc, &first, type, 0u, BUSTER_TAPE_GATE_EVALUATED);
    }
}

// Whether a constant conditional's skipped arm `v` (of class `cls`) is a float's or a double's constant that no
// integer holds exactly (BUSTER_TAPE_LAST_SKIPPED_FRACTION, #4727). A long double's isn't read: wider, it is none.
static inline bool tape_cc_fraction_arm(const TapeCC* cc, const TapeValue* v, uint32_t cls)
{
    (void)cc;
    bool fraction = false;
    if (__builtin_expect(v->kind == TAPE_VALUE_IMM && tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT), 0))
    {
        const double d = tape_imm_double(v->imm);
        fraction = !(d >= -9223372036854775808.0 && d < 9223372036854775808.0 && __builtin_trunc(d) == d);
    }
    return fraction;
}

// The same conditional, joined: its set is its value's, `x`. Where the conditional is the whole of a call's format
// argument, the call takes the set by its callee's value, whatever code its later arguments make (one such waits
// at a time; a second before the first's call is the unit's leave).
static __attribute__((noinline, cold)) void tape_cc_format_joined(TapeCC* cc, const TapeValue* x)
{
    const TapeOp* const parent = cc->otop;
    cc->format_set_index = (uint32_t)(x - cc->values);
    cc->format_set_here = tape_cc_here(cc);
    // (The callee's value is read under a call's operator alone: another operator's `a` is no value's index.)
    if (cc->format_set_count != 0 && parent->kind == TAPE_OP_CALL && cc->values[parent->a].kind == TAPE_VALUE_GLOBAL)
    {
        const TapeValue* const callee = cc->values + parent->a;
        uint32_t calls = cc->compiled->sym_calls[callee->sym];
        if ((calls & BUSTER_TAPE_CALL_ASKED) == 0)
        {
            calls = tape_cc_call_ask(cc, callee->sym);
        }
        const uint32_t mark = (calls & BUSTER_TAPE_CALL_FORMAT) != 0 ? tape_cc_format_mark_of(cc, callee->sym) : 0u;
        if ((mark & 255u) != 0 && ((mark >> 8) & 255u) == (uint32_t)(x - callee) - 1u)
        {
            if (cc->format_arms_callee != 0)
            {
                tape_cc_bail(cc, "a conditional of string literals as a format, inside another's call");
            }
            cc->format_arms_callee = parent->a + 1u;
            cc->format_arms_count = cc->format_set_count;
            memcpy(cc->format_arms, cc->format_set, sizeof(cc->format_arms));
        }
    }
}

// The library's absolute value functions (-Wabsolute-value, #3820) and fortified memory/string functions
// (-Wfortify-source, #4293): matched once per symbol in tape_cc_call_ask so ordinary calls pay zero name lookups.
static const char* const tape_absolutes[] = { "abs", "labs", "llabs", "fabs", "fabsf", "fabsl", "cabs", "cabsf", "cabsl" };

#define BUSTER_TAPE_FORTIFY_MEMORY  0u
#define BUSTER_TAPE_FORTIFY_STRING  1u
#define BUSTER_TAPE_FORTIFY_LIMITED 2u

typedef struct TapeFortify TapeFortify;
struct TapeFortify
{
    const char* name;
    uint8_t length;
    uint8_t kind;
};

static const TapeFortify tape_fortify[] = {
    { "memcpy", 6, BUSTER_TAPE_FORTIFY_MEMORY },
    { "memmove", 7, BUSTER_TAPE_FORTIFY_MEMORY },
    { "mempcpy", 7, BUSTER_TAPE_FORTIFY_MEMORY },
    { "memset", 6, BUSTER_TAPE_FORTIFY_MEMORY },
    { "strcpy", 6, BUSTER_TAPE_FORTIFY_STRING },
    { "stpcpy", 6, BUSTER_TAPE_FORTIFY_STRING },
    { "strcat", 6, BUSTER_TAPE_FORTIFY_STRING },
    { "strncpy", 7, BUSTER_TAPE_FORTIFY_LIMITED },
    { "stpncpy", 8, BUSTER_TAPE_FORTIFY_LIMITED },
    { "strncat", 7, BUSTER_TAPE_FORTIFY_LIMITED },
};

// A call of the library's abs, labs, llabs, fabs, fabsf or fabsl (#3820): clang's -Wabsolute-value, a warning -w turns
// off, where the argument's type, before its promotion, is unsigned (`_Bool`, an unsigned char), of the other kind
// (an integer for fabs, a floating value for abs) or wider than the parameter (a long for abs, a long double for fabs).
static __attribute__((noinline, cold)) void tape_cc_absolute_check(TapeCC* cc, uint32_t sym, const TapeValue* args, uint32_t argc, const char* named)
{
    const TapeObjSym* const symbol = cc->compiled->syms + sym;
    const uint32_t function_type = symbol->type;
    const TapeType* const function = cc->types + (function_type >> BUSTER_TAPE_TYPE_SHIFT);
    if (argc == 1u && (symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED)) == 0 &&
        (named != NULL || (symbol->ident != 0 && symbol->name == 0)) &&
        tape_cc_class(cc, function_type) == TAPE_CLASS_FUNCTION && function->count == 1u)
    {
        // BUSTER_TAPE_CALL_ABS shares bit 0x20 with BUSTER_TAPE_CALL_FORTIFY: confirm the name is an abs family member.
        const char* const text = named != NULL ? named : tape_ident_text(cc->tape->names, symbol->ident);
        const uint32_t length = named != NULL ? (uint32_t)strlen(named) : tape_ident_length(cc->tape->names, symbol->ident);
        bool is_abs = false;
        for (uint32_t i = 0; i < sizeof(tape_absolutes) / sizeof(tape_absolutes[0]); i += 1)
        {
            is_abs = is_abs || (strlen(tape_absolutes[i]) == length && memcmp(tape_absolutes[i], text, length) == 0);
        }
        if (is_abs)
        {
            const uint32_t parameter = tape_cc_class(cc, cc->params[function->first]);
            const uint32_t argument = tape_cc_class(cc, args[0].type);
            const uint32_t floats = BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80);
            const bool integer = tape_class_in(argument, BUSTER_TAPE_CLASSES_INTEGER);
            const bool unsigned_argument = integer && (!tape_class_in(argument, BUSTER_TAPE_CLASSES_SIGNED) || argument == TAPE_CLASS_BOOL);
            const bool kind = integer != tape_class_in(parameter, BUSTER_TAPE_CLASSES_INTEGER) || tape_class_in(argument, floats) != tape_class_in(parameter, floats);
            // (cabs, cabsf and cabsl take a complex value: a floating argument is the other kind, and a wider complex one
            // is truncated, #4730.)
            const bool wider = tape_class_in(argument, BUSTER_TAPE_CLASSES_INTEGER | floats | BUSTER_TAPE_CLASSES_COMPLEX) && tape_class_sizes[argument] > tape_class_sizes[parameter];
            if (unsigned_argument || kind || wider)
            {
                tape_cc_bail_warning(cc, "an absolute value function's argument of an unsigned type, of the other kind or wider than its parameter (-Wabsolute-value)");
            }
        }
    }
}

// A printf's or a scanf's call, `sym` the callee, `args` its `argc` arguments (#3820): the unit leaves where clang's
// -Wformat family (on by default) would say something. A literal format's conversions are read against the data
// arguments: a type the conversion doesn't take, too few or too many arguments, a conversion clang doesn't know, a
// '\0' in the format, a '%c' of a _Bool. A format that isn't a literal is -Wformat-security's where no data argument
// follows it. Positional arguments (`%1$d`) and scanf's sets are wider: the unit leaves.
static __attribute__((noinline, cold)) void tape_cc_format_check(TapeCC* cc, uint32_t sym, const TapeValue* args, uint32_t argc, const char* named, uint32_t calls)
{
    // (A deprecated or unavailable function's call rides the same mark: -Wdeprecated-declarations, #3820. So does an
    // absolute value function's. `calls` is this call's marks: an explicit __builtin_ call's ABS (#4251) rides it
    // where the shared symbol's cache has the plain name's answer only.)
    if ((cc->compiled->sym_calls[sym] & BUSTER_TAPE_CALL_DEPRECATED) != 0)
    {
        tape_cc_bail(cc, "a call of a deprecated or unavailable function (-Wdeprecated-declarations)");
    }
    if (((cc->compiled->sym_calls[sym] | calls) & BUSTER_TAPE_CALL_ABS) != 0)
    {
        tape_cc_absolute_check(cc, sym, args, argc, named);
    }
    uint32_t at = (sym * 2654435761u) >> 22;
    while (cc->format_syms[at] != sym && cc->format_syms[at] != 0)
    {
        at = (at + 1u) & (BUSTER_TAPE_CALL_TABLE - 1u);
    }
    const uint32_t mark = cc->format_syms[at] == sym ? cc->format_marks[at] : 0u;
    const uint32_t nonnull = cc->format_syms[at] == sym ? cc->format_nonnull[at] : 0u;
    // A null pointer constant for a nonnull parameter: an integer 0, or one made a pointer (-Wnonnull). The
    // parameters are the callee's type's; nonnull without indices names its pointers.
    const uint32_t function_type = cc->compiled->syms[sym].type;
    const bool prototyped = tape_cc_class(cc, function_type) == TAPE_CLASS_FUNCTION;
    const TapeType* const function = cc->types + (function_type >> BUSTER_TAPE_TYPE_SHIFT);
    for (uint32_t i = 0; i < argc && i < 32u && nonnull != 0 && prototyped; i += 1)
    {
        // (A constant 0 first: most arguments aren't one, and their types aren't looked at.)
        if (args[i].kind != TAPE_VALUE_IMM || args[i].imm != 0 || ((nonnull >> i) & 1u) == 0)
        {
            continue;
        }
        const bool null = tape_class_in(tape_cc_class(cc, args[i].type), BUSTER_TAPE_CLASSES_INTEGER) || tape_cc_class(cc, args[i].type) == TAPE_CLASS_PTR;
        const bool pointer = i < function->count && tape_cc_class(cc, cc->params[function->first + i]) == TAPE_CLASS_PTR;
        if (null && (pointer || nonnull != UINT32_MAX))
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_NONNULL, "a null pointer constant for a nonnull parameter (-Wnonnull)");
        }
    }
    const uint32_t kind = mark & 255u;
    const uint32_t index = (mark >> 8) & 255u;
    const uint32_t first = (mark >> 16) & 255u;
    // A builtin format family's format argument is nonnull (#4744), marks or not.
    if (kind != 0 && index < argc && args[index].kind == TAPE_VALUE_IMM && args[index].imm == 0)
    {
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_NONNULL, "a null format argument (-Wnonnull)");
    }
    const bool scan = kind == BUSTER_TAPE_FORMAT_SCANF || kind == BUSTER_TAPE_FORMAT_VSCANF;
    const bool listed = kind == BUSTER_TAPE_FORMAT_PRINTF || kind == BUSTER_TAPE_FORMAT_SCANF;
    const char* reason = NULL;
    // A reason that is no -Wformat warning, which the unit leaves for whatever the command turns off (#4733).
    bool unread = false;
    if (kind != 0 && index < argc)
    {
        const TapeValue* const format = args + index;
        TapeCompiled* const compiled = cc->compiled;
        // The format's literals: its own, or a conditional's (tape_cc_format_arms), each read as the format: the set
        // the call was given, or the last one's where the format is still its value (the last argument's, with no
        // code since). A data argument that no conversion takes is clang's to say only where no literal takes every
        // argument (UncoveredArgHandler): `uncovered` counts the literals that leave one.
        uint32_t uncovered = 0;
        uint32_t literals[BUSTER_TAPE_FORMAT_ARMS * 2u] = { (uint32_t)format->disp, format->type };
        uint32_t literal_count = (uint32_t)tape_cc_string_literal(cc, format);
        if (cc->format_arms_callee == (uint32_t)(args - cc->values))
        {
            memcpy(literals, cc->format_arms, sizeof(literals));
            literal_count = cc->format_arms_count;
            cc->format_arms_callee = 0;
        }
        else if (format->kind == TAPE_VALUE_REG && cc->format_set_count != 0 && cc->format_set_index == (uint32_t)(format - cc->values) && cc->format_set_here == tape_cc_here(cc))
        {
            memcpy(literals, cc->format_set, sizeof(literals));
            literal_count = cc->format_set_count;
        }
        // A format made from a literal that isn't one (a cast's, an offset's, a constant conditional's arm), or a
        // conditional with a literal arm and another (#4725): clang reads the literal, the path doesn't.
        const bool made = (format->kind == TAPE_VALUE_GLOBAL || format->kind == TAPE_VALUE_ADDR_GLOBAL) && format->sym == compiled->section_syms[TAPE_SECTION_STRINGS];
        if (literal_count == BUSTER_TAPE_FORMAT_PARTIAL || (literal_count == 0 && made))
        {
            reason = "a format made from a string literal that the path doesn't read: a cast, a conditional's arm (-Wformat)";
            literal_count = 0;
        }
        else if (literal_count == 0)
        {
            reason = listed && argc == first ? "a format that isn't a string literal, without data arguments (-Wformat-security)" : NULL;
#if BUSTER_TAPE_WALL
            // -Wformat=2's -Wformat-nonliteral (#4648): any format that isn't a literal, in the -Wall variant (wider than
            // clang, which is quiet on one that is a parameter of a function whose own format attribute names it), which no
            // -Wno-format turns off.
            unread = reason == NULL && (cc->request->wall_families & BUSTER_C_TAPE_WALL_FORMAT_NONLITERAL) != 0;
            reason = unread ? "a format that isn't a string literal (-Wformat-nonliteral)" : reason;
#endif
        }
        for (uint32_t literal = 0; literal < literal_count && reason == NULL; literal += 1)
        {
            const uint8_t* const text = compiled->sections[TAPE_SECTION_STRINGS].bytes + literals[literal * 2u];
            const uint32_t length = cc->types[literals[literal * 2u + 1u] >> BUSTER_TAPE_TYPE_SHIFT].count - 1u;
            uint32_t next = listed ? first : UINT32_MAX;
            for (uint32_t i = 0; i < length && reason == NULL; i += 1)
            {
                if (text[i] == 0)
                {
                    reason = "a format with a '\\0' in its body (-Wformat)";
                }
                else if (text[i] == '%')
                {
                    i += 1;
                    if (i < length && text[i] == '%')
                    {
                        continue;
                    }
                    uint32_t digits = i;
                    while (digits < length && text[digits] >= '0' && text[digits] <= '9')
                    {
                        digits += 1;
                    }
                    const bool suppressed = scan && i < length && text[i] == '*';
                    // Flags, the width and the precision (a '*' takes an int argument of its own).
                    uint32_t flag_bits = 0;
                    while (!scan && i < length && (text[i] == '-' || text[i] == '+' || text[i] == ' ' || text[i] == '#' || text[i] == '0'))
                    {
                        flag_bits |= text[i] == '-' ? 1u : text[i] == '+' ? 2u : text[i] == ' ' ? 4u : text[i] == '#' ? 8u : 16u;
                        i += 1;
                    }
                    bool width_present = false;
                    bool precision_present = false;
                    i += suppressed;
                    for (uint32_t part = 0; part < 2u && reason == NULL; part += 1)
                    {
                        if (part == 1u && !(i < length && text[i] == '.' && !scan))
                        {
                            break;
                        }
                        i += part;
                        if (i < length && text[i] == '*' && !scan)
                        {
                            if (part == 0u)
                            {
                                width_present = true;
                            }
                            else
                            {
                                precision_present = true;
                            }
                            i += 1;
                            if (next != UINT32_MAX)
                            {
                                // (An unsigned int's too: clang's -Wformat takes a width's type by its size and
                                // rank, as int's, #4252.)
                                reason = next >= argc ? "a format with more conversions than data arguments (-Wformat-insufficient-args)"
                                                      : (tape_cc_class(cc, args[next].type) == TAPE_CLASS_I32 || tape_cc_class(cc, args[next].type) == TAPE_CLASS_U32 ||
                                                         tape_cc_class(cc, args[next].type) == TAPE_CLASS_I16 ||
                                                         tape_cc_class(cc, args[next].type) == TAPE_CLASS_I8 || tape_cc_class(cc, args[next].type) == TAPE_CLASS_U8 ||
                                                         tape_cc_class(cc, args[next].type) == TAPE_CLASS_U16 || tape_cc_class(cc, args[next].type) == TAPE_CLASS_BOOL)
                                                            ? NULL
                                                            : "a format's field width or precision of a type that isn't int (-Wformat)";
                                next += 1;
                            }
                        }
                        const uint32_t digits_begin = i;
                        while (i < length && text[i] >= '0' && text[i] <= '9')
                        {
                            i += 1;
                        }
                        if (i != digits_begin)
                        {
                            if (part == 0u)
                            {
                                width_present = true;
                            }
                            else
                            {
                                precision_present = true;
                            }
                        }
                    }
                    if (reason != NULL)
                    {
                        break;
                    }
                    if (digits < length && text[digits] == '$')
                    {
                        reason = "a format with positional arguments, which the path doesn't read";
                        unread = true;
                        break;
                    }
                    // The length modifier.
                    uint32_t size = 0; // 0 none, 1 hh, 2 h, 3 l, 4 ll (q, L for an integer), 5 L, 6 j z t
                    if (i < length && text[i] == 'h')
                    {
                        size = i + 1u < length && text[i + 1u] == 'h' ? 1u : 2u;
                        i += size == 1u ? 2u : 1u;
                    }
                    else if (i < length && text[i] == 'l')
                    {
                        size = i + 1u < length && text[i + 1u] == 'l' ? 4u : 3u;
                        i += size == 4u ? 2u : 1u;
                    }
                    else if (i < length && (text[i] == 'q' || text[i] == 'L'))
                    {
                        size = text[i] == 'q' ? 4u : 5u;
                        i += 1;
                    }
                    else if (i < length && (text[i] == 'j' || text[i] == 'z' || text[i] == 't'))
                    {
                        size = 6;
                        i += 1;
                    }
                    const uint8_t conversion = i < length ? text[i] : 0u;
                    // A flag, width or precision clang forbids with this conversion (#4744): the path
                    // doesn't say it, so the unit leaves.
                    if (!scan && reason == NULL && conversion != 0u && conversion != 'm' && conversion != '%')
                    {
                        const bool floating = conversion == 'f' || conversion == 'F' || conversion == 'e' || conversion == 'E' || conversion == 'g' ||
                                              conversion == 'G' || conversion == 'a' || conversion == 'A';
                        const bool bad = (conversion == 'n' && width_present) ||
                                         ((conversion == 'c' || conversion == 'p' || conversion == 'n') && precision_present) ||
                                         ((flag_bits & 8u) != 0 && !(conversion == 'o' || conversion == 'x' || conversion == 'X' || floating)) ||
                                         ((flag_bits & 16u) != 0 && (conversion == 'c' || conversion == 's' || conversion == 'p' || conversion == 'n')) ||
                                         ((flag_bits & 2u) != 0 && !(conversion == 'd' || conversion == 'i' || floating)) ||
                                         ((flag_bits & 4u) != 0 && !(conversion == 'd' || conversion == 'i' || floating)) ||
                                         ((flag_bits & 1u) != 0 && conversion == 'n') || ((flag_bits & 6u) == 6u) || ((flag_bits & 17u) == 17u);
                        if (bad)
                        {
                            reason = "a format flag, width or precision used with a conversion clang forbids (-Wformat)";
                        }
                    }
                    static const uint8_t integer_wants[7] = { 'i', 'c', 'i', 'l', 'L', 'L', 'l' };
                    static const uint8_t pointee_basics[7] = { TAPE_BASIC_INT, TAPE_BASIC_SCHAR, TAPE_BASIC_SHORT, TAPE_BASIC_LONG, TAPE_BASIC_LLONG, TAPE_BASIC_LLONG, TAPE_BASIC_LONG };
                    uint32_t want = 0;
                    uint32_t basic = TAPE_BASIC_COUNT;
                    bool character = false;
                    if (scan)
                    {
                        // scanf: every conversion takes a pointer, to what it reads.
                        if (conversion == 'd' || conversion == 'i' || conversion == 'o' || conversion == 'u' || conversion == 'x' || conversion == 'X' || conversion == 'n')
                        {
                            static const uint8_t scan_basics[7] = { TAPE_BASIC_INT, TAPE_BASIC_SCHAR, TAPE_BASIC_SHORT, TAPE_BASIC_LONG, TAPE_BASIC_LLONG, TAPE_BASIC_LLONG, TAPE_BASIC_LONG };
                            want = 'n';
                            basic = scan_basics[size];
                        }
                        else if ((conversion == 's' || conversion == 'c') && size == 0u)
                        {
                            want = 's';
                        }
                        else if ((conversion == 'f' || conversion == 'e' || conversion == 'g' || conversion == 'a' || conversion == 'E' || conversion == 'G' || conversion == 'F' || conversion == 'A') &&
                                 (size == 0u || size == 3u || size == 5u))
                        {
                            want = 'n';
                            basic = size == 0u ? TAPE_BASIC_FLOAT : (size == 3u ? TAPE_BASIC_DOUBLE : TAPE_BASIC_LDOUBLE);
                        }
                        else if (conversion == 'p' && size == 0u)
                        {
                            want = 'p';
                        }
                        else
                        {
                            reason = "a scanf's conversion the path doesn't read";
                            unread = true;
                        }
                    }
                    else if (conversion == 'd' || conversion == 'i' || conversion == 'o' || conversion == 'u' || conversion == 'x' || conversion == 'X')
                    {
                        want = size == 5u ? 'L' : integer_wants[size];
                    }
                    else if (conversion == 'c' && (size == 0u || size == 3u))
                    {
                        want = 'i';
                        character = true;
                    }
                    else if (conversion == 's' && (size == 0u || size == 3u))
                    {
                        want = size == 0u ? 's' : 'w';
                    }
                    else if (conversion == 'p' && size == 0u)
                    {
                        want = 'p';
                    }
                    else if (conversion == 'n' && size != 5u)
                    {
                        want = 'n';
                        basic = pointee_basics[size];
                    }
                    else if ((conversion == 'f' || conversion == 'F' || conversion == 'e' || conversion == 'E' || conversion == 'g' || conversion == 'G' || conversion == 'a' ||
                              conversion == 'A') && (size == 0u || size == 3u || size == 5u))
                    {
                        want = size == 5u ? 'D' : 'd';
                    }
                    else
                    {
                        reason = "a format's conversion clang doesn't take (-Wformat-invalid-specifier, -Wformat)";
                    }
                    if (reason == NULL && next != UINT32_MAX && !suppressed)
                    {
                        if (next >= argc)
                        {
                            reason = "a format with more conversions than data arguments (-Wformat-insufficient-args)";
                        }
                        else if (!tape_cc_format_takes(cc, args + next, want, basic) || (character && tape_cc_format_truth(cc, args + next)))
                        {
                            reason = "a format's conversion of a data argument of another type (-Wformat)";
                        }
                        next += 1;
                    }
                    if (scan && conversion == '[')
                    {
                        reason = "a scanf's set, which the path doesn't read";
                        unread = true;
                    }
                }
            }
            uncovered += (uint32_t)(next != UINT32_MAX && next < argc);
        }
        if (reason == NULL && literal_count != 0 && uncovered == literal_count)
        {
            reason = "a format with more data arguments than conversions (-Wformat-extra-args)";
        }
    }
    if (reason != NULL && unread)
    {
        tape_cc_bail(cc, reason);
    }
    else if (reason != NULL)
    {
        // -Wformat's own, its children's too (-Wformat-security, -insufficient-args, -extra-args, -invalid-specifier).
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_FORMAT, reason);
    }
}

// The format mark a call record gave sym (0: none). A declaration's nonnull attribute records its entry with no mark,
// so the entry's presence doesn't say that a format is known (#4382).
static __attribute__((cold, noinline)) uint32_t tape_cc_format_mark_of(const TapeCC* cc, uint32_t sym)
{
    uint32_t at = (sym * 2654435761u) >> 22;
    while (cc->format_syms[at] != sym && cc->format_syms[at] != 0)
    {
        at = (at + 1u) & (BUSTER_TAPE_CALL_TABLE - 1u);
    }
    return cc->format_syms[at] == sym ? cc->format_marks[at] : 0u;
}

static __attribute__((cold, noinline)) uint32_t tape_cc_call_ask(TapeCC* cc, uint32_t sym)
{
    TapeCompiled* const compiled = cc->compiled;
    const TapeObjSym* const symbol = compiled->syms + sym;
    uint32_t calls = compiled->sym_calls[sym] | BUSTER_TAPE_CALL_ASKED;
    const CTapeRequest* const request = cc->request;
    // Whether the name is one of the unit's library builtins: the driver's answer where it gives one (none under
    // -fno-builtin, nor of a name -fno-builtin-NAME names, #4251), else every name below is taken for one.
    // (A library builtin's function, whose symbol has its name, is asked by it: tape_cc_library_builtin_marks, #4253.)
    bool library = true;
    if ((symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED)) == 0 && symbol->ident != 0 && symbol->name == 0 && request != NULL &&
        request->feature_query != NULL)
    {
        const uint32_t marks = request->feature_query(request->feature_context, C_TAPE_QUERY_LIBRARY_FUNCTION_MARKS,
                                                      (const uint8_t*)tape_ident_text(cc->tape->names, symbol->ident), tape_ident_length(cc->tape->names, symbol->ident));
        library = (marks & BUSTER_C_TAPE_LIBRARY_BUILTIN) != 0;
        calls |= ((marks & BUSTER_C_TAPE_LIBRARY_PURE) != 0 ? BUSTER_TAPE_CALL_PURE : 0u) | ((marks & BUSTER_C_TAPE_LIBRARY_NORETURN) != 0 ? BUSTER_TAPE_CALL_NORETURN : 0u);
        // (A declared format attribute keeps its mark; a nonnull-only record of glibc's fprintf, vfprintf or fscanf
        // doesn't hide the library's, #4382.)
        if ((marks & BUSTER_C_TAPE_LIBRARY_FORMAT) != 0 && tape_cc_format_mark_of(cc, sym) == 0)
        {
            // A library printf or scanf: its format's index, and its data arguments after it unless a va_list's.
            const uint32_t kind = (marks >> 4) & 15u;
            const uint32_t index = (marks >> 8) & 255u;
            const uint32_t first = kind == BUSTER_TAPE_FORMAT_PRINTF || kind == BUSTER_TAPE_FORMAT_SCANF ? index + 1u : 0xffu;
            tape_cc_call_record(cc, sym, kind | (index << 8) | (first << 16), 0u);
            calls |= BUSTER_TAPE_CALL_FORMAT;
        }
    }
    if (symbol->ident != 0)
    {
        const char* const text = tape_ident_text(cc->tape->names, symbol->ident);
        const uint32_t length = tape_ident_length(cc->tape->names, symbol->ident);
        if ((symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED)) == 0 && symbol->name == 0 && library)
        {
            // The library's absolute value functions, by their names (#3820), where they are builtins: clang's
            // -Wabsolute-value asks the declaration's builtin.
            for (uint32_t i = 0; i < sizeof(tape_absolutes) / sizeof(tape_absolutes[0]); i += 1)
            {
                calls |= strlen(tape_absolutes[i]) == length && memcmp(tape_absolutes[i], text, length) == 0 ? BUSTER_TAPE_CALL_ABS : 0u;
            }
        }
        // Fortified memory/string functions (including memset) share bit 0x20 so tape_cc_call skips them on ordinary calls.
        // Only where the name is a library builtin of the unit (#4251): under -fno-builtin or -fno-builtin-NAME clang
        // gives no fortify warning for the plain call, and the path takes it.
        for (uint32_t i = 0; i < sizeof(tape_fortify) / sizeof(tape_fortify[0]) && library; i += 1)
        {
            calls |= tape_fortify[i].length == length && memcmp(tape_fortify[i].name, text, length) == 0 ? BUSTER_TAPE_CALL_FORTIFY : 0u;
        }
    }
    compiled->sym_calls[sym] = (uint8_t)calls;
    return calls;
}

// Load one GP argument into its ABI register, including narrow parameter truncation (I8/U8/I16/U16/BOOL) without
// falling out to tape_cc_call_general (#3743).
static inline void tape_cc_load_arg_gp(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t reg)
{
    if (__builtin_expect(from == to || !tape_class_in(to, BUSTER_TAPE_CLASSES_NARROW), 1))
    {
        tape_cc_load_into(cc, v, from, tape_class_promote(to), reg);
    }
    else if (to == TAPE_CLASS_BOOL)
    {
        if (v->kind == TAPE_VALUE_IMM)
        {
            tape_x_mov_ri(cc, reg, v->imm != 0 ? 1 : 0, true);
        }
        else
        {
            const bool wide_from = tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE);
            tape_cc_load_into(cc, v, from, wide_from ? from : TAPE_CLASS_I32, reg);
            tape_x_rr(cc, 0x85u | (wide_from ? BUSTER_TAPE_X_W : 0u), reg, reg);
            tape_x_rr(cc, 0x95u | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, reg);
            tape_x_rr(cc, 0xb6u | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, reg, reg);
        }
    }
    else if (v->kind == TAPE_VALUE_IMM)
    {
        tape_x_mov_ri(cc, reg, (int64_t)(uint32_t)tape_imm_normalize(to, v->imm), true);
    }
    else
    {
        static const uint16_t narrow_rr[TAPE_CLASS_I32] = {
            [TAPE_CLASS_I8] = 0xbe | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM,
            [TAPE_CLASS_U8] = 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM,
            [TAPE_CLASS_I16] = 0xbf | BUSTER_TAPE_X_0F,
            [TAPE_CLASS_U16] = 0xb7 | BUSTER_TAPE_X_0F,
        };
        const bool wide_from = tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE);
        tape_cc_load_into(cc, v, from, wide_from ? from : TAPE_CLASS_I32, reg);
        tape_x_rr(cc, narrow_rr[to], reg, reg);
    }
}

// Fast out-of-line path for calls involving small register records (INTEGER, SSE, or mixed: e.g. RAD's String8,
// Vec2F32, Rng2F32, Vec4F32) and/or scalar F32/F64 arguments and returns: avoids TapeArg places[64] (2 KB stack frame)
// and the pending bitmask solver when all args fit in the 6 GP + 8 XMM ABI registers without overlap, while keeping
// the hot plain-GP path in tape_cc_call untouched (#3743).
static __attribute__((noinline)) bool tape_cc_call_record_fast(TapeCC* cc, TapeValue* callee, TapeValue* args, uint32_t argc,
                                                               const uint32_t* params, uint32_t param_count,
                                                               uint32_t result_type, uint32_t result_class, bool through_pointer, uint32_t made_zeros)
{
    bool handled = false;
    bool res_ok = tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_VOID));
    uint32_t res_abi_lo = 0;
    uint32_t res_abi_hi = 0;
    if (!res_ok && result_class == TAPE_CLASS_RECORD)
    {
        const TapeType* const rt = cc->types + (result_type >> BUSTER_TAPE_TYPE_SHIFT);
        if (rt->kind != TAPE_TYPE_VECTOR && (rt->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0 && rt->abi != BUSTER_TAPE_ABI_MEMORY && !tape_cc_record_holds_vector(cc, result_type))
        {
            res_abi_lo = tape_abi_eightbyte(rt->abi, 0);
            res_abi_hi = tape_abi_eightbyte(rt->abi, 1);
            res_ok = (res_abi_lo == BUSTER_TAPE_ABI_INTEGER || res_abi_lo == BUSTER_TAPE_ABI_SSE) &&
                     (res_abi_hi == 0 || res_abi_hi == BUSTER_TAPE_ABI_INTEGER || res_abi_hi == BUSTER_TAPE_ABI_SSE);
        }
    }
    if (res_ok && argc <= 6u && argc == param_count &&
        (through_pointer ? (callee->kind == TAPE_VALUE_LOCAL || callee->kind == TAPE_VALUE_GLOBAL || callee->kind == TAPE_VALUE_IND || callee->kind == TAPE_VALUE_REG)
                         : callee->kind == TAPE_VALUE_GLOBAL) &&
        (callee->kind != TAPE_VALUE_IND || callee->index == 0))
    {
        // kind_tag: 0 = GP scalar, 1 = 8B record, 2 = 16B record, 3 = F32/F64 scalar.
        uint8_t kind_tag[6];
        uint8_t rec_sse[6];
        uint8_t from_cls[6];
        uint8_t to_cls[6];
        uint8_t reg0[6];
        uint8_t reg1[6];
        uint32_t gp_used = 0;
        uint32_t xmm_used = 0;
        uint32_t gp_held = tape_cc_value_gp_mask(callee);
        uint32_t xmm_held = 0;
        bool simple = true;
        for (uint32_t i = 0; i < argc && simple; i += 1)
        {
            TapeValue* const v = args + i;
            const uint32_t from = tape_cc_decay(cc, v);
            const uint32_t to_type = params[i];
            const uint32_t to = tape_cc_class(cc, to_type);
            if (BUSTER_TAPE_TYPES_DIFFER(v->type, to_type))
            {
                const uint32_t shape = BUSTER_TAPE_ARGUMENT_SHAPE(made_zeros, i, v);
                if (__builtin_expect(BUSTER_TAPE_CONVERSION_TARGET(from, to), 0) && BUSTER_TAPE_CONVERSION_SUSPECT(v, from, to, shape))
                {
                    tape_cc_conversion_check(cc, v, to_type, shape, BUSTER_TAPE_GATE_EVALUATED);
                }
                if (BUSTER_TAPE_POINTERS_DIFFER(v->type, to_type, from))
                {
                    tape_cc_qualifier_check(cc, v, to_type);
                }
                else if (BUSTER_TAPE_ENUMS_DIFFER(v->type, to_type))
                {
                    tape_cc_enum_conversion(cc, v->type, to_type);
                }
            }
            if (to == TAPE_CLASS_RECORD)
            {
                const TapeType* const rec = cc->types + (to_type >> BUSTER_TAPE_TYPE_SHIFT);
                const uint32_t first = rec->abi == BUSTER_TAPE_ABI_MEMORY ? 0u : tape_abi_eightbyte(rec->abi, 0);
                const uint32_t second = rec->abi == BUSTER_TAPE_ABI_MEMORY ? 0u : tape_abi_eightbyte(rec->abi, 1);
                const uint32_t need_gp = (uint32_t)(first == BUSTER_TAPE_ABI_INTEGER) + (uint32_t)(second == BUSTER_TAPE_ABI_INTEGER);
                const uint32_t need_xmm = (uint32_t)(first == BUSTER_TAPE_ABI_SSE) + (uint32_t)(second == BUSTER_TAPE_ABI_SSE);
                const bool abi_ok = (first == BUSTER_TAPE_ABI_INTEGER || first == BUSTER_TAPE_ABI_SSE) &&
                                    (second == 0 || second == BUSTER_TAPE_ABI_INTEGER || second == BUSTER_TAPE_ABI_SSE);
                simple = from == TAPE_CLASS_RECORD && (rec->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0 && rec->kind != TAPE_TYPE_VECTOR && (rec->marks & BUSTER_TAPE_MARK_TRANSPARENT) == 0 &&
                         (rec->size == 8u || rec->size == 16u) && tape_cc_size(cc, v->type) == rec->size && abi_ok &&
                         gp_used + need_gp <= 6u && xmm_used + need_xmm <= 8u &&
                         ((v->kind == TAPE_VALUE_LOCAL && v->reg == TAPE_RBP) || (v->kind == TAPE_VALUE_IND && v->index == 0)) &&
                         (v->type & BUSTER_TAPE_TYPE_VOLATILES) == 0 &&
                         !tape_cc_argument_refused(cc, to_type, to) && !tape_cc_record_holds_vector(cc, to_type);
                if (simple)
                {
                    kind_tag[i] = second != 0 ? 2u : 1u;
                    rec_sse[i] = (uint8_t)((uint32_t)(first == BUSTER_TAPE_ABI_SSE) | ((uint32_t)(second == BUSTER_TAPE_ABI_SSE) << 1));
                    reg0[i] = first == BUSTER_TAPE_ABI_SSE ? (uint8_t)(xmm_used++) : tape_arg_gp_regs[gp_used++];
                    reg1[i] = second == 0 ? 0xffu : (second == BUSTER_TAPE_ABI_SSE ? (uint8_t)(xmm_used++) : tape_arg_gp_regs[gp_used++]);
                    gp_held |= tape_cc_value_gp_mask(v);
                }
            }
            else if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
            {
                simple = from == to && v->kind != TAPE_VALUE_FLAGS && v->kind != TAPE_VALUE_IND_SLOT && xmm_used < 8u;
                if (simple)
                {
                    kind_tag[i] = 3u;
                    to_cls[i] = (uint8_t)to;
                    reg0[i] = (uint8_t)(xmm_used++);
                    gp_held |= tape_cc_value_gp_mask(v);
                    xmm_held |= v->kind == TAPE_VALUE_XMM ? (1u << v->reg) : 0u;
                }
            }
            else
            {
                simple = tape_class_in(from, BUSTER_TAPE_CLASSES_GP) && tape_class_in(to, BUSTER_TAPE_CLASSES_GP) &&
                         v->kind != TAPE_VALUE_FLAGS && gp_used < 6u;
                if (simple)
                {
                    kind_tag[i] = 0;
                    from_cls[i] = (uint8_t)from;
                    to_cls[i] = (uint8_t)to;
                    reg0[i] = tape_arg_gp_regs[gp_used++];
                    reg1[i] = 0xffu;
                    gp_held |= tape_cc_value_gp_mask(v);
                }
            }
        }
        static const uint32_t targets[7] = { 0, 1u << TAPE_RDI, (1u << TAPE_RDI) | (1u << TAPE_RSI), (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RDX),
                                             (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RDX) | (1u << TAPE_RCX),
                                             (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RDX) | (1u << TAPE_RCX) | (1u << TAPE_R8),
                                             (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RDX) | (1u << TAPE_RCX) | (1u << TAPE_R8) | (1u << TAPE_R9) };
        const uint32_t xmm_targets = (1u << xmm_used) - 1u;
        if (simple && cc->bail == NULL && (gp_held & targets[gp_used]) == 0 && (xmm_held & xmm_targets) == 0)
        {
            int32_t result_slot = 0;
            if (result_class == TAPE_CLASS_RECORD)
            {
                const uint32_t size = tape_cc_size(cc, result_type);
                const uint32_t align = tape_cc_align(cc, result_type);
                result_slot = tape_cc_temp_slot(cc, (size + 15u) & ~15u, align < 16u ? 16u : align);
            }
            for (uint32_t i = 0; i < argc; i += 1)
            {
                TapeValue* const v = args + i;
                if (kind_tag[i] == 0)
                {
                    tape_cc_load_arg_gp(cc, v, from_cls[i], to_cls[i], reg0[i]);
                }
                else if (kind_tag[i] == 3u)
                {
                    if (v->kind == TAPE_VALUE_XMM)
                    {
                        if (v->reg != reg0[i])
                        {
                            tape_x_rr(cc, 0x28 | BUSTER_TAPE_X_0F, reg0[i], v->reg);
                        }
                        cc->xmm_free |= 1u << v->reg;
                    }
                    else if (v->kind == TAPE_VALUE_IMM)
                    {
                        TapeValue copy = *v;
                        const uint32_t saved = cc->xmm_free;
                        cc->xmm_free = 1u << reg0[i];
                        tape_cc_to_xmm(cc, &copy, to_cls[i]);
                        cc->xmm_free = saved;
                    }
                    else
                    {
                        tape_x_rm(cc, tape_x_load_ops[to_cls[i]], reg0[i], v, 0);
                        tape_cc_release(cc, v);
                    }
                }
                else
                {
                    const uint32_t base_reg = v->kind == TAPE_VALUE_LOCAL ? TAPE_RBP : v->reg;
                    const uint32_t op0 = (rec_sse[i] & 1u) != 0 ? (0x10u | BUSTER_TAPE_X_F2 | BUSTER_TAPE_X_0F) : (0x8bu | BUSTER_TAPE_X_W);
                    tape_x_rb(cc, op0, reg0[i], base_reg, v->disp);
                    if (kind_tag[i] == 2u)
                    {
                        const uint32_t op1 = (rec_sse[i] & 2u) != 0 ? (0x10u | BUSTER_TAPE_X_F2 | BUSTER_TAPE_X_0F) : (0x8bu | BUSTER_TAPE_X_W);
                        tape_x_rb(cc, op1, reg1[i], base_reg, v->disp + 8);
                    }
                    tape_cc_release(cc, v);
                }
            }
            if (!through_pointer)
            {
                const TapeObjSym* const symbol = cc->compiled->syms + callee->sym;
                uint8_t* const p = cc->cp;
                p[0] = 0xe8;
                memset(p + 1, 0, 4);
                cc->cp = p + 5;
                if (cc->dead == 0)
                {
                    const uint32_t at = (uint32_t)(p + 1 - cc->text);
                    const uint32_t flags = symbol->flags;
                    if ((flags & BUSTER_TAPE_SYM_STATIC) != 0)
                    {
                        // A static function's call, defined yet or not: a fixup, which the unit's end patches, and the record of
                        // what calls it (tape_cc_unreached_end, #4590).
                        tape_object_fixup(cc->compiled, at, callee->sym);
                    }
                    else if ((flags & BUSTER_TAPE_SYM_DEFINED) != 0 && cc->direct_calls && symbol->section == TAPE_SECTION_TEXT)
                    {
                        const int32_t rel = (int32_t)((int64_t)symbol->value - ((int64_t)at + 4));
                        memcpy(p + 1, &rel, 4);
                        cc->compiled->syms[callee->sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
                    }
                    else
                    {
                        tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, at, callee->sym, -4, R_X86_64_PLT32);
                    }
                }
            }
            else if (callee->kind == TAPE_VALUE_REG)
            {
                tape_x_rr(cc, 0xff, 2, callee->reg);
            }
            else
            {
                tape_x_rm(cc, 0xff, 2, callee, 0);
            }
            cc->gp_free = BUSTER_TAPE_GP_TEMPS;
            cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
            cc->vtop = callee;
            *callee = (TapeValue){ .type = result_type, .kind = TAPE_VALUE_VOID };
            if (result_class == TAPE_CLASS_RECORD)
            {
                callee->kind = TAPE_VALUE_LOCAL;
                callee->reg = TAPE_RBP;
                callee->disp = result_slot;
                callee->flags = BUSTER_TAPE_VALUE_TEMPORARY;
                uint32_t gp_r = 0;
                uint32_t xmm_r = 0;
                if (res_abi_lo == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm_r++, TAPE_RBP, result_slot);
                }
                else
                {
                    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, gp_r++ == 0 ? TAPE_RAX : TAPE_RDX, TAPE_RBP, result_slot);
                }
                if (res_abi_hi == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm_r, TAPE_RBP, result_slot + 8);
                }
                else if (res_abi_hi == BUSTER_TAPE_ABI_INTEGER)
                {
                    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, gp_r == 0 ? TAPE_RAX : TAPE_RDX, TAPE_RBP, result_slot + 8);
                }
            }
            else if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_FLOAT))
            {
                callee->kind = TAPE_VALUE_XMM;
                callee->reg = 0;
                cc->xmm_free &= ~1u;
            }
            else if (result_class != TAPE_CLASS_VOID)
            {
                callee->kind = TAPE_VALUE_REG;
                callee->reg = TAPE_RAX;
                callee->flags = (uint8_t)(tape_class_sizes[result_class] <= 4u ? BUSTER_TAPE_VALUE_DIRTY : 0);
                cc->gp_free &= ~(1u << TAPE_RAX);
            }
            handled = true;
        }
    }
    return handled;
}

static __attribute__((noinline)) void tape_cc_call_general(TapeCC* cc, TapeValue* callee, TapeValue* args, uint32_t argc, const TapeType* function, const uint32_t* params, uint32_t param_count, uint32_t result_type, uint32_t result_class, bool variadic, bool old_style, bool through_pointer, uint32_t made_zeros);

// The bytes left from a frame address, by the rbp-based bindings it is in. A binding with another base register has a
// displacement of its own, so it is no frame object here. An address holds no provenance (pointer arithmetic is folded
// into its displacement), so the objects it is inside are the ones that count, and the least of their bytes left is
// taken (a stale binding can only lower it: more leaves, never fewer). An address inside none but ending just past an
// object has no bytes of it, so it counts as zero; one in no binding at all is unknown and silent, as the full
// pipeline is for a compound literal. An address that is one past one object and inside the next is the next object's
// here: no provenance tells them apart, which is the residual of #4293.
static bool tape_cc_fortify_local(const TapeCC* cc, int32_t disp, uint64_t* remaining)
{
    uint64_t inside = UINT64_MAX;
    bool past = false;
    // The frame bindings the function has made (TapeCC's frame_idents), or every identifier once that list overflowed.
    const uint32_t count = cc->frame_overflow ? cc->ident_capacity : cc->frame_count;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint32_t ident = cc->frame_overflow ? i : cc->frame_idents[i];
        const TapeValue* const binding = cc->bindings + ident;
        const uint64_t size = binding->kind == TAPE_VALUE_LOCAL && binding->reg == TAPE_RBP ? tape_cc_size(cc, binding->type) : 0;
        const int64_t offset = (int64_t)disp - (int64_t)binding->disp;
        if (size != 0 && offset >= 0 && (uint64_t)offset < size && size - (uint64_t)offset < inside)
        {
            inside = size - (uint64_t)offset;
        }
        past = past || (size != 0 && offset >= 0 && (uint64_t)offset == size);
    }
    if (inside != UINT64_MAX)
    {
        *remaining = inside;
    }
    else if (past)
    {
        *remaining = 0;
    }
    return inside != UINT64_MAX || past;
}

// The least size of an over-aligned local (its binding is an IND_SLOT: tape_cc_overaligned_local), or UINT64_MAX when there
// is none. Its address is loaded from its slot, so it decays to a register with no object: an unknown destination may be
// one of these (#4293).
static uint64_t tape_cc_fortify_overaligned(const TapeCC* cc)
{
    uint64_t least = UINT64_MAX;
    const uint32_t count = cc->frame_overflow ? cc->ident_capacity : cc->frame_count;
    for (uint32_t i = 0; cc->overaligned_locals != 0 && i < count; i += 1)
    {
        const uint32_t ident = cc->frame_overflow ? i : cc->frame_idents[i];
        const TapeValue* const binding = cc->bindings + ident;
        const uint64_t size = binding->kind == TAPE_VALUE_IND_SLOT ? tape_cc_size(cc, binding->type) : 0;
        if (size != 0 && size < least)
        {
            least = size;
        }
    }
    return least;
}

// A global object, sized by its symbol's type even where this unit only declares it. Its displacement may reach its end,
// which leaves nothing, as the symbol says where the object ends; one past its end or before its start leaves nothing
// either, as clang's object size has it (#4507, `buf + 8`, `buf - 1`).
static bool tape_cc_fortify_global(const TapeCC* cc, const TapeValue* v, uint64_t* remaining)
{
    const uint64_t size = tape_cc_size(cc, cc->compiled->syms[v->sym].type);
    const bool known = size != 0;
    if (known)
    {
        *remaining = v->disp >= 0 && (uint64_t)v->disp <= size ? size - (uint64_t)v->disp : 0u;
    }
    return known;
}

// The bytes left from a frame address `to` a constant step made from `from` (#4507): by the object `from` is inside, as
// clang sizes a pointer derived from it (none past its end or before its start), not by an object that starts where it
// ends. False where `from` is in no frame object.
static bool tape_cc_fortify_stepped(const TapeCC* cc, int32_t from, int32_t to, uint64_t* remaining)
{
    bool known = false;
    const uint32_t count = cc->frame_overflow ? cc->ident_capacity : cc->frame_count;
    for (uint32_t i = 0; !known && i < count; i += 1)
    {
        const uint32_t ident = cc->frame_overflow ? i : cc->frame_idents[i];
        const TapeValue* const binding = cc->bindings + ident;
        const uint64_t size = binding->kind == TAPE_VALUE_LOCAL && binding->reg == TAPE_RBP ? tape_cc_size(cc, binding->type) : 0;
        const int64_t start = (int64_t)from - (int64_t)binding->disp;
        if (size != 0 && start >= 0 && (uint64_t)start < size)
        {
            const int64_t offset = (int64_t)to - (int64_t)binding->disp;
            *remaining = offset >= 0 && (uint64_t)offset <= size ? size - (uint64_t)offset : 0u;
            known = true;
        }
    }
    return known;
}

// The bytes left from an address that names an object: an array-typed local or global (a member's too), or the address of
// a local or a global. A pointer-typed value is a pointer read, whose object is not proven, so clang's check is silent.
// A frame address a constant step made, and a global's array's register address, are sized by the object they came from.
static bool tape_cc_fortify_remaining(const TapeCC* cc, const TapeValue* v, uint64_t* remaining)
{
    const uint32_t strings = cc->compiled->section_syms[TAPE_SECTION_STRINGS];
    bool known = false;
    if (v->kind == TAPE_VALUE_ADDR_LOCAL && cc->step_valid && v->disp == cc->step_to && tape_cc_fortify_stepped(cc, cc->step_from, cc->step_to, remaining))
    {
        known = true;
    }
    else if ((v->kind == TAPE_VALUE_LOCAL && tape_cc_class(cc, v->type) == TAPE_CLASS_ARRAY) || v->kind == TAPE_VALUE_ADDR_LOCAL)
    {
        known = tape_cc_fortify_local(cc, v->disp, remaining);
    }
    else if (((v->kind == TAPE_VALUE_REG_DISP && v->sym != 0) || (v->kind == TAPE_VALUE_REG && v->reg == cc->decayed_reg && v->sym == cc->decayed_sym && v->sym != 0)) &&
             v->sym < cc->compiled->sym_count && v->sym != strings)
    {
        // (A global's object its array decayed to a register and a constant step moved, #4507: past its end or before its
        // start, none is left; one that wasn't a global's array has no symbol, as a pointer read's.)
        known = tape_cc_fortify_global(cc, &(TapeValue){ .kind = v->kind, .sym = v->sym, .disp = v->kind == TAPE_VALUE_REG ? 0 : v->disp }, remaining);
    }
    else if (((v->kind == TAPE_VALUE_GLOBAL && tape_cc_class(cc, v->type) == TAPE_CLASS_ARRAY) || v->kind == TAPE_VALUE_ADDR_GLOBAL) && v->sym != strings)
    {
        known = tape_cc_fortify_global(cc, v, remaining);
    }
    else if (v->kind == TAPE_VALUE_IND && tape_cc_class(cc, v->type) == TAPE_CLASS_ARRAY && v->index == 0 && v->reg != TAPE_RBP && v->sym != 0 && v->sym != strings)
    {
        // A global object reached through its symbol's address in a register (the GOT's, for a global the unit doesn't bind):
        // the IND keeps the object's symbol, and its displacement is the object's.
        known = tape_cc_fortify_global(cc, v, remaining);
    }
    return known;
}

// The length a string literal's address reads, to its NUL and with the NUL: zero when no NUL follows. An offset into the
// literal (a decayed "abc" + k) reads the same bytes as the full pipeline does (#4293).
static uint64_t tape_cc_fortify_literal(const TapeCC* cc, int32_t disp)
{
    const TapeSectionBytes* const section = cc->compiled->sections + TAPE_SECTION_STRINGS;
    uint64_t length = 0;
    if (disp >= 0 && (uint64_t)disp < section->used)
    {
        const uint8_t* const begin = section->bytes + disp;
        const uint8_t* const nul = memchr(begin, 0, section->used - (uint64_t)disp);
        length = nul != NULL ? (uint64_t)(nul - begin) + 1u : 0;
    }
    return length;
}

// A call of one of those functions leaves the path when the full pipeline's check can print for it (#4293): the destination
// names an object (tape_cc_fortify_remaining), and a constant length is more bytes than are left from it, or a string
// literal's length is. A source that is not a literal is not measured, and a destination that names no object is silent,
// as clang's check is; so is a dynamic length.
static __attribute__((noinline, cold)) void tape_cc_fortify_call(TapeCC* cc, const TapeValue* callee, const TapeValue* args, uint32_t argc, const char* named)
{
    const uint32_t ident = cc->compiled->syms[callee->sym].ident;
    const TapeFortify* fortify = NULL;
    if (ident != 0)
    {
        // (A library builtin's call is checked by its function's name, `named`, #4253.)
        const char* const name = named != NULL ? named : tape_ident_text(cc->tape->names, ident);
        const uint32_t length = named != NULL ? (uint32_t)strlen(named) : tape_ident_length(cc->tape->names, ident);
        for (uint32_t i = 0; fortify == NULL && i < sizeof(tape_fortify) / sizeof(tape_fortify[0]); i += 1)
        {
            if (tape_fortify[i].length == length && memcmp(tape_fortify[i].name, name, length) == 0)
            {
                fortify = tape_fortify + i;
            }
        }
    }
    uint64_t remaining = 0;
    bool leave = false;
    // The bytes the call writes: a literal source's length to its NUL, or a constant length. None for a dynamic length or a
    // source that isn't a literal, and then the destination is never looked up.
    uint64_t need = 0;
    if (fortify != NULL && argc >= 2u)
    {
        if (fortify->kind == BUSTER_TAPE_FORTIFY_STRING)
        {
            const uint32_t strings = cc->compiled->section_syms[TAPE_SECTION_STRINGS];
            const bool literal = (args[1].kind == TAPE_VALUE_GLOBAL || args[1].kind == TAPE_VALUE_ADDR_GLOBAL) && args[1].sym == strings;
            need = literal ? tape_cc_fortify_literal(cc, args[1].disp) : 0;
        }
        else if (argc >= 3u && args[2].kind == TAPE_VALUE_IMM)
        {
            need = (uint64_t)args[2].imm;
        }
    }
    if (need != 0)
    {
        if (tape_cc_fortify_remaining(cc, args, &remaining))
        {
            leave = need > remaining;
        }
        else
        {
            // An object the path doesn't size: an over-aligned local's address, which decays from its slot, may be the destination.
            leave = need > tape_cc_fortify_overaligned(cc);
        }
    }
    if (leave)
    {
        tape_cc_bail_warning(cc, "a memory or string function's length past its destination's object (-Wfortify-source)");
    }
}

// A call of a function whose transparent union's parameter another declaration made its first member's type
// (BUSTER_TAPE_CALL_PLAIN): each pointer argument for such a parameter is asked as for a plain pointer's, the other
// members' types clang's -Wincompatible-pointer-types (#3820).
static __attribute__((noinline, cold)) void tape_cc_plain_check(TapeCC* cc, const TapeValue* callee, const TapeValue* args, uint32_t argc)
{
    if ((callee->type & BUSTER_TAPE_TYPE_DEPTH) == 0 && tape_cc_class(cc, callee->type) == TAPE_CLASS_FUNCTION)
    {
        const TapeType* const function = cc->types + (callee->type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t* const params = cc->params + function->first;
        const uint32_t transparent_count = cc->transparent_count;
        for (uint32_t i = 0; i < argc && i < function->count && cc->bail == NULL; i += 1)
        {
            bool transparent = false;
            for (uint32_t t = 0; t < transparent_count; t += 1)
            {
                transparent = transparent || tape_cc_unqualified(cc->transparent_types[t]) == tape_cc_unqualified(params[i]);
            }
            const uint32_t from = tape_cc_class(cc, args[i].type);
            if (transparent && BUSTER_TAPE_POINTERS_DIFFER(args[i].type, params[i], from))
            {
                cc->transparent_count = 0;
                tape_cc_qualifier_check(cc, args + i, params[i]);
                cc->transparent_count = transparent_count;
            }
        }
    }
}

// Whether `type` is a packed record's member's address: a pointer to the member's packed view (tape_cc_address_packed,
// #4109), which only a unit with a packed record has (TapeCC.packed_records).
static inline bool tape_cc_packed_pointer(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) == 1u && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].marks & BUSTER_TAPE_MARK_PACKED_VIEW) != 0;
}

// A variadic call's arguments that are a packed record's member's address (tape_cc_address_packed, #4109): no parameter
// converts them, so clang keeps its -Waddress-of-packed-member.
static __attribute__((noinline, cold)) void tape_cc_packed_variadic(TapeCC* cc, const TapeValue* args, uint32_t count)
{
    for (uint32_t i = 0; i < count; i += 1)
    {
        if (tape_cc_packed_pointer(cc, args[i].type))
        {
            tape_cc_bail_warning(cc, "a packed record's member's address as a variadic argument (-Waddress-of-packed-member)");
        }
    }
}

// A builtin's arguments that are a packed record's member's address (#4109): the builtins that check their own
// arguments' types, as __builtin_constant_p and the atomic ones do, convert them to no parameter's type, so clang keeps
// its -Waddress-of-packed-member (an atomic one has left already for its object's alignment, tape_cc_atomic_operand). (Wider than clang for a builtin with a prototype, as __builtin_prefetch's `const
// void *`, which discards it: the unit leaves needlessly.)
static __attribute__((noinline, cold)) void tape_cc_packed_builtin(TapeCC* cc, const TapeValue* args, uint32_t count)
{
    for (uint32_t i = 0; i < count; i += 1)
    {
        if (tape_cc_packed_pointer(cc, args[i].type))
        {
            tape_cc_bail_warning(cc, "a packed record's member's address as a builtin's argument (-Waddress-of-packed-member)");
        }
    }
}
static void tape_cc_tail_epilogue(TapeCC* cc, uint32_t jump);

// Whether two types are similar, as clang's musttail check asks of a caller's and a callee's parameters and results
// (hasSimilarType): the same but for their qualifiers at any level, through pointers and arrays.
static __attribute__((noinline, cold)) bool tape_cc_types_similar(const TapeCC* cc, uint32_t a, uint32_t b)
{
    bool similar = ((a ^ b) & ~BUSTER_TAPE_TYPE_QUALIFIERS) == 0;
    uint32_t depth = 0;
    while (!similar && depth < 8u && ((a ^ b) & BUSTER_TAPE_TYPE_DEPTH) == 0)
    {
        const TapeType* const x = cc->types + (a >> BUSTER_TAPE_TYPE_SHIFT);
        const TapeType* const y = cc->types + (b >> BUSTER_TAPE_TYPE_SHIFT);
        if (x->kind == TAPE_TYPE_ARRAY && y->kind == TAPE_TYPE_ARRAY && x->count == y->count && x->flags == y->flags)
        {
            a = x->inner;
            b = y->inner;
            similar = ((a ^ b) & ~BUSTER_TAPE_TYPE_QUALIFIERS) == 0;
            depth += 1;
        }
        else
        {
            depth = 8u;
        }
    }
    return similar;
}

// Whether two function types are one signature to clang's musttail check: similar results and parameters, both with
// prototypes and neither variadic (a definition's and a declaration's types are two handles).
static __attribute__((noinline, cold)) bool tape_cc_function_types_same(const TapeCC* cc, uint32_t a, uint32_t b)
{
    const TapeType* const x = cc->types + (a >> BUSTER_TAPE_TYPE_SHIFT);
    const TapeType* const y = cc->types + (b >> BUSTER_TAPE_TYPE_SHIFT);
    bool same = tape_cc_types_similar(cc, x->inner, y->inner) && x->count == y->count && (x->flags & (BUSTER_TAPE_TYPE_OLD_STYLE | BUSTER_TAPE_TYPE_VARIADIC)) == 0 &&
                (y->flags & (BUSTER_TAPE_TYPE_OLD_STYLE | BUSTER_TAPE_TYPE_VARIADIC)) == 0;
    for (uint32_t i = 0; i < x->count && same; i += 1)
    {
        same = tape_cc_types_similar(cc, cc->params[x->first + i], cc->params[y->first + i]);
    }
    return same;
}

// A musttail return's call (#4245, tape_cc_musttail), its arguments in their registers: the return's first call, which
// is its whole expression (tape_cc_musttail_shape), is a jump: the frame is left and the callee jumped to, as
// clang's tail call: the homes' registers restored, `leave`, then `jmp` (a pointer's callee first in r11, which no
// restore and no argument holds). The callee's type must be the caller's own: clang refuses a musttail call of any
// other signature, and of a function's whose types are only compatible the path can't tell. False for a call that
// isn't the return's (an argument's).
static __attribute__((noinline, cold)) bool tape_cc_tail_call(TapeCC* cc, TapeValue* callee, uint32_t function_type, bool through_pointer)
{
    const bool whole = cc->musttail == 1;
    bool jumped = false;
    if (!whole)
    {
    }
    else if (!tape_cc_function_types_same(cc, function_type, cc->function_type))
    {
        tape_cc_bail(cc, "a musttail call of a function whose type isn't the caller's");
    }
    else if ((cc->frame_rare & 2u) != 0)
    {
        // (Its callee would return to the caller's caller past the saves' loads, #4252.)
        tape_cc_bail(cc, "a musttail call in a function of preserve_most's convention");
    }
    else
    {
        if (through_pointer && callee->kind == TAPE_VALUE_REG && callee->reg != TAPE_R11)
        {
            tape_x_rr(cc, BUSTER_TAPE_X_W | 0x8b, TAPE_R11, callee->reg);
        }
        else if (through_pointer && callee->kind != TAPE_VALUE_REG)
        {
            tape_x_rm(cc, BUSTER_TAPE_X_W | 0x8b, TAPE_R11, callee, 0);
        }
        tape_cc_tail_epilogue(cc, through_pointer ? 3u : 5u);
        if (through_pointer)
        {
            tape_x_rr(cc, 0xff, 4, TAPE_R11);
        }
        else
        {
            const TapeObjSym* const symbol = cc->compiled->syms + callee->sym;
            uint8_t* const p = cc->cp;
            p[0] = 0xe9;
            memset(p + 1, 0, 4);
            cc->cp = p + 5;
            if (cc->dead == 0)
            {
                const uint32_t at = (uint32_t)(p + 1 - cc->text);
                const uint32_t flags = symbol->flags;
                if ((flags & BUSTER_TAPE_SYM_STATIC) != 0)
                {
                    // A static function's call, defined yet or not: a fixup, which the unit's end patches, and the record of
                    // what calls it (tape_cc_unreached_end, #4590).
                    tape_object_fixup(cc->compiled, at, callee->sym);
                }
                else if ((flags & BUSTER_TAPE_SYM_DEFINED) != 0 && cc->direct_calls && symbol->section == TAPE_SECTION_TEXT)
                {
                    const int32_t rel = (int32_t)((int64_t)symbol->value - ((int64_t)at + 4));
                    memcpy(p + 1, &rel, 4);
                    cc->compiled->syms[callee->sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
                }
                else
                {
                    tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, at, callee->sym, -4, R_X86_64_PLT32);
                }
            }
        }
        cc->musttail = 2;
        jumped = true;
    }
    return jumped;
}


// A call of the library's fabs, fabsf or fabsl where it is the builtin (#4732): clang emits no call at -O0 either (its
// llvm.fabs), so a unit that names them needs no libm. The function is the library's: an external declaration of no
// asm label the unit doesn't define, prototyped as the library's; its argument converted to the parameter's type as
// a call's is, then its sign cleared (__builtin_fabs's code, x87's fabs for a long double). False, and nothing made,
// where the call stays one.
static __attribute__((noinline, cold)) bool tape_cc_absolute_inline(TapeCC* cc, TapeValue* callee, TapeValue* args, uint32_t argc)
{
    bool inlined = false;
    const TapeObjSym* const symbol = cc->compiled->syms + callee->sym;
    const uint32_t function_type = symbol->type;
    if (argc == 1u && callee->kind == TAPE_VALUE_GLOBAL && (symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED)) == 0 && symbol->ident != 0 && symbol->name == 0 &&
        tape_cc_class(cc, function_type) == TAPE_CLASS_FUNCTION)
    {
        const TapeType* const function = cc->types + (function_type >> BUSTER_TAPE_TYPE_SHIFT);
        const char* const text = tape_ident_text(cc->tape->names, symbol->ident);
        const uint32_t length = tape_ident_length(cc->tape->names, symbol->ident);
        const uint32_t cls = length == 4u && memcmp(text, "fabs", 4) == 0    ? TAPE_CLASS_F64
                             : length == 5u && memcmp(text, "fabsf", 5) == 0 ? TAPE_CLASS_F32
                             : length == 5u && memcmp(text, "fabsl", 5) == 0 ? TAPE_CLASS_F80
                                                                             : TAPE_CLASS_VOID;
        const bool prototyped = cls != TAPE_CLASS_VOID && function->count == 1u && (function->flags & (BUSTER_TAPE_TYPE_OLD_STYLE | BUSTER_TAPE_TYPE_VARIADIC)) == 0 &&
                                tape_cc_class(cc, function->inner) == cls && tape_cc_class(cc, cc->params[function->first]) == cls;
        const uint32_t from = prototyped ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
        if (prototyped && tape_class_in(from, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80)) && !tape_class_in(from, BUSTER_TAPE_CLASSES_COMPLEX))
        {
            const uint32_t type = cc->params[function->first];
            if (from != cls)
            {
                tape_cc_convert(cc, args, from, type);
            }
            args->type = type;
            TapeValue result;
            if (cls == TAPE_CLASS_F80)
            {
                tape_cc_f80_push(cc, args, TAPE_CLASS_F80);
                tape_x_x87(cc, 0xd9, 0xe1);
                tape_cc_f80_pop_temp(cc, args);
                result = args[0];
                result.type = function->inner;
                args[0].kind = TAPE_VALUE_VOID;
            }
            else
            {
                result = tape_cc_builtin_classify(cc, cls == TAPE_CLASS_F64 ? CBUILTIN_FABS : CBUILTIN_FABSF, args, 1u, 0u);
                result.type = function->inner;
            }
            if (args[0].kind != TAPE_VALUE_VOID)
            {
                tape_cc_discard(cc, args);
            }
            cc->vtop = callee;
            *callee = result;
            inlined = cc->bail == NULL;
        }
    }
    return inlined;
}

// A call of an always_inline C99 inline definition's name (#4700): its body's, the unit's own local function. clang
// inlines every such call, at -O0 too, so its object has no reference to the name, which no other unit need define;
// the name's address stays the external one's, as clang's. A call of the body being compiled is recursive (#4850):
// clang inlines no call of a recursive always_inline definition, each stays a reference to the external name, so
// the pair goes (its body is then suppressed at the unit's end); one in code no path reaches still reaches the body,
// as its fixup is dropped with the dead span.
static __attribute__((noinline, cold)) void tape_cc_always_inline_callee(TapeCC* cc, TapeValue* callee)
{
    for (uint32_t i = 0; i < cc->always_inline_count; i += 1)
    {
        if (cc->always_inline_pairs[2u * i] == callee->sym)
        {
            if (cc->always_inline_pairs[2u * i + 1u] == cc->function_sym && cc->unreachable == 0)
            {
                cc->always_inline_count -= 1u;
                cc->always_inline_pairs[2u * i] = cc->always_inline_pairs[2u * cc->always_inline_count];
                cc->always_inline_pairs[2u * i + 1u] = cc->always_inline_pairs[2u * cc->always_inline_count + 1u];
                i -= 1u;
            }
            else
            {
                callee->sym = cc->always_inline_pairs[2u * i + 1u];
            }
        }
    }
}

static __attribute__((noinline)) void tape_cc_call(TapeCC* cc)
{
    TapeOp* const op = cc->otop;
    cc->otop = op - 1;
    TapeValue* const callee = cc->values + op->a;
    if (__builtin_expect(cc->always_inline_count != 0, 0) && callee->kind == TAPE_VALUE_GLOBAL)
    {
        tape_cc_always_inline_callee(cc, callee);
    }
    // A library builtin's function's name (#4253), which its call's checks read.
    const char* named = NULL;
    cc->calls += 1;
    // What the call is to the full pipeline's checks (#3820): an effect, but for a const or pure function's; and a
    // noreturn or warn_unused_result function's mark. A builtin's call counts as an effect.
    // (`(&g)()` calls g by its address: the same marks, #4728.)
    const bool named_function = callee->kind == TAPE_VALUE_GLOBAL ||
                                (__builtin_expect(callee->kind == TAPE_VALUE_ADDR_GLOBAL, 0) && tape_cc_class(cc, cc->compiled->syms[callee->sym].type) == TAPE_CLASS_FUNCTION);
    uint32_t calls = named_function ? cc->compiled->sym_calls[callee->sym] : BUSTER_TAPE_CALL_ASKED;
    if (__builtin_expect(callee->kind == TAPE_VALUE_GLOBAL && cc->diagnose_count != 0 && cc->dead == 0, 0))
    {
        // A direct call of a function declared with the error or warning attribute (#4744): clang diagnoses it
        // where an object is emitted, which the path doesn't.
        for (uint32_t i = 0; i < cc->diagnose_count; i += 1)
        {
            if (cc->diagnose_syms[i] == callee->sym + 1u)
            {
                tape_cc_bail(cc, "a call of a function declared with the error or warning attribute");
                break;
            }
        }
    }
    if (__builtin_expect((calls & BUSTER_TAPE_CALL_ASKED) == 0, 0))
    {
        calls = tape_cc_call_ask(cc, callee->sym);
    }
    // A pointer to a function another module may define, read through the GOT: the IND keeps its symbol, whose format
    // mark (tape_cc_global_symbol) asks for the call's check as a function's does (#4725).
    if (__builtin_expect(callee->kind == TAPE_VALUE_IND && callee->sym != 0, 0))
    {
        calls |= cc->compiled->sym_calls[callee->sym] & BUSTER_TAPE_CALL_FORMAT;
    }
    if (callee->kind == TAPE_VALUE_BUILTIN)
    {
        // No path goes on past __builtin_unreachable or __builtin_trap, and a const or pure builtin's unused value is
        // -Wunused-value's (tape_builtin_calls). A library builtin's call is its function's (#4253).
        calls = (uint32_t)callee->imm >= TAPE_BUILTIN_LIBRARY ? tape_cc_builtin_library_callee(cc, callee, &named) : calls | tape_builtin_calls((uint32_t)callee->imm);
    }
    _Static_assert(BUSTER_TAPE_CALL_PURE == BUSTER_TAPE_LAST_EFFECT && BUSTER_TAPE_CALL_NORETURN == BUSTER_TAPE_LAST_NORETURN &&
                   BUSTER_TAPE_CALL_MUST_USE == BUSTER_TAPE_LAST_MUST_USE, "a call's marks are its shape's bits, a pure one's the effect's");
    TapeValue* const args = callee + 1;
    const uint32_t argc = (uint32_t)(cc->vtop - callee);
    // The arguments that are a 0 an operation made (`1 - 1`, a cast's): for a pointer's parameter, clang's
    // -Wnon-literal-null-conversion. The commas marked the others; the last one's shape is the current one (#3820; past
    // the fifteenth, any one's mark is every constant 0's: wider).
    const uint32_t last_slot = BUSTER_TAPE_ARGUMENT_BIT(argc - 1u);
    const uint32_t made_zeros = BUSTER_TAPE_CALL_MARKS(op) | (((uint32_t)(argc != 0) & BUSTER_TAPE_ARGUMENT_MARK(cc->vtop, cc->last)) << last_slot);
    if (__builtin_expect((cc->last & BUSTER_TAPE_LAST_WALL_SHIFT) != 0, 0) && argc != 0)
    {
        // (The last argument's shape is the current one: a << for a _Bool parameter, #4731.)
        BUSTER_TAPE_WALL_ARGUMENT(cc, callee, argc - 1u, cc->last);
    }
    if (__builtin_expect((uint32_t)(argc != 0) & (uint32_t)((cc->last & BUSTER_TAPE_LAST_CONSTANT_TRUTH) != 0), 0))
    {
        tape_cc_truth_argument(cc, callee, argc - 1u);
    }
    cc->last = (calls & (BUSTER_TAPE_CALL_PURE | BUSTER_TAPE_CALL_NORETURN | BUSTER_TAPE_CALL_MUST_USE)) ^ BUSTER_TAPE_LAST_EFFECT;
    if (__builtin_expect((calls & (BUSTER_TAPE_CALL_FORMAT | BUSTER_TAPE_CALL_DEPRECATED | BUSTER_TAPE_CALL_ABS | BUSTER_TAPE_CALL_PLAIN)) != 0 || named != NULL, 0))
    {
        if (((calls & BUSTER_TAPE_CALL_FORTIFY) != 0 || named != NULL) && callee->kind == TAPE_VALUE_GLOBAL && argc >= 2u)
        {
            if (argc == 3u && args[2].kind == TAPE_VALUE_IMM && args[2].imm == 0 && cc->compiled->syms[callee->sym].ident == cc->id_memset)
            {
                tape_cc_bail_warning(cc, "a memset call with a zero size");
            }
            tape_cc_fortify_call(cc, callee, args, argc, named);
        }
        if ((calls & BUSTER_TAPE_CALL_PLAIN) != 0)
        {
            tape_cc_plain_check(cc, callee, args, argc);
        }
        if ((calls & (BUSTER_TAPE_CALL_FORMAT | BUSTER_TAPE_CALL_DEPRECATED | BUSTER_TAPE_CALL_ABS)) != 0)
        {
            tape_cc_format_check(cc, callee->sym, args, argc, named, calls);
        }
        if ((calls & BUSTER_TAPE_CALL_ABS) != 0 && cc->vtop->kind != TAPE_VALUE_FLAGS && tape_cc_absolute_inline(cc, callee, args, argc))
        {
            return;
        }
    }
    if (__builtin_expect(cc->dead != 0, 0))
    {
        tape_cc_dead_call(cc, callee, calls);
    }
    if (cc->vtop->kind == TAPE_VALUE_FLAGS)
    {
        // The last argument's condition is made a value before the call's first code.
        tape_cc_flags_to_reg(cc, cc->vtop);
    }
    if (callee->kind == TAPE_VALUE_BUILTIN)
    {
        cc->builtin_made_zeros = made_zeros;
        tape_cc_builtin(cc, callee, args, argc);
        // After the builtin's own refusals, as an atomic one's of its object's alignment (tape_cc_atomic_operand, #4304),
        // which come first: the arguments keep their types where the result is written (to the callee's value).
        if (__builtin_expect(cc->packed_records != 0, 0))
        {
            tape_cc_packed_builtin(cc, args, argc);
        }
        return;
    }
#if BUSTER_TAPE_DWARF
    // The call's row: where its callee was named, if that is another line than the code before it.
    tape_dwarf_row(cc, ((uint64_t)op->c << 32) | op->b);
#endif
    uint32_t function_type = callee->type;
    const uint32_t callee_class = tape_cc_class(cc, function_type);
    bool through_pointer = false;
    if (callee_class == TAPE_CLASS_PTR)
    {
        function_type -= 1u;
        through_pointer = true;
    }
    if (tape_cc_class(cc, function_type) != TAPE_CLASS_FUNCTION || argc > BUSTER_TAPE_CALL_ARGS)
    {
        tape_cc_bail(cc, argc > BUSTER_TAPE_CALL_ARGS ? "a call with more arguments than the path places" : "a call of something that isn't a function");
        cc->vtop = callee;
        callee->kind = TAPE_VALUE_IMM;
        callee->type = BUSTER_TAPE_T_INT;
        return;
    }
    const TapeType* const function = cc->types + (function_type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t param_count = function->count;
    const bool old_style = (function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0;
    const bool variadic = (function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0;
    const uint32_t* const params = cc->params + function->first;
    const uint32_t result_type = function->inner;
    const uint32_t result_class = tape_cc_class(cc, result_type);
    if (__builtin_expect(old_style, 0))
    {
        if (argc != 0)
        {
            // Arguments for a function declared without a prototype (-Wdeprecated-non-prototype, #3820):
            // valid in pre-C23 C with default argument promotions (warning only, suppressed by -w, #4641).
            if (cc->request->c23)
            {
                tape_cc_bail(cc, "arguments passed to a function without a prototype (-Wdeprecated-non-prototype)");
            }
            else
            {
                tape_cc_bail_warning(cc, "arguments passed to a function without a prototype (-Wdeprecated-non-prototype)");
            }
        }
    }
    else if (argc < param_count || (argc > param_count && !variadic))
    {
        tape_cc_bail(cc, "a call with the wrong number of arguments");
    }
    else if (__builtin_expect(cc->packed_records != 0, 0) && argc > param_count)
    {
        tape_cc_packed_variadic(cc, args + param_count, argc - param_count);
    }
    if (__builtin_expect(result_class >= TAPE_CLASS_RECORD, 0) && (result_class == TAPE_CLASS_UNSUPPORTED || result_class == TAPE_CLASS_ARRAY || tape_cc_result_refused(cc, result_type, result_class)))
    {
        tape_cc_bail(cc, "a call whose result's type the path doesn't return");
    }
    if (__builtin_expect(cc->target_calls, 0) && callee->kind == TAPE_VALUE_GLOBAL && !through_pointer)
    {
        // A direct call in a unit with a target attribute: clang's check of target features (#3820).
        tape_cc_target_call(cc, callee->sym, args, argc, old_style ? NULL : params, old_style ? 0u : param_count, result_type);
    }

    BUSTER_TAPE_STREAM_CALL(cc, callee, function_type, through_pointer);
    // The values under the call leave the registers it clobbers (skipped when all temp registers are already free).
    if (callee > cc->values && (cc->gp_free != BUSTER_TAPE_GP_TEMPS || cc->xmm_free != BUSTER_TAPE_XMM_TEMPS))
    {
        tape_cc_spill_all(cc, cc->values, callee - 1);
    }

    // The common call: at most six general arguments (including narrow I8/U8/I16/U16/BOOL targets) loaded directly
    // into their ABI registers in forward or reverse order whenever no live later argument or callee is clobbered.
    if (argc <= 6u && tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_VOID)) && cc->bail == NULL)
    {
        uint8_t from_classes[6];
        uint8_t to_classes[6];
        uint32_t arg_masks[6];
        const uint32_t callee_mask = tape_cc_value_gp_mask(callee);
        uint32_t held = callee_mask;
        // A musttail return through an indexed table (#4245): its callee's value is loaded to r11 below, before any
        // argument is loaded, so its index and base registers need not survive the loads. The index's evaluation
        // already happened, before the arguments', as the tokens were read. A callee that is no object (a statement
        // expression's, marked temporary) is not this case: it keeps the general call and the musttail bail.
        const bool musttail_indexed = cc->musttail == 1 && through_pointer && callee->kind == TAPE_VALUE_IND && callee->index != 0 &&
                                      (callee->flags & BUSTER_TAPE_VALUE_TEMPORARY) == 0;
        bool simple = (through_pointer ? (callee->kind == TAPE_VALUE_LOCAL || callee->kind == TAPE_VALUE_GLOBAL || callee->kind == TAPE_VALUE_IND || callee->kind == TAPE_VALUE_REG)
                                       : callee->kind == TAPE_VALUE_GLOBAL) &&
                      (callee->kind != TAPE_VALUE_IND || callee->index == 0 || musttail_indexed);
        for (uint32_t i = 0; i < argc && simple; i += 1)
        {
            TapeValue* const v = args + i;
            const uint32_t from = tape_cc_decay(cc, v);
            const uint32_t to = i < param_count ? tape_cc_class(cc, params[i]) : tape_class_promote(from);
            if (i < param_count && BUSTER_TAPE_TYPES_DIFFER(v->type, params[i]))
            {
                const uint32_t shape = BUSTER_TAPE_ARGUMENT_SHAPE(made_zeros, i, v);
                if (__builtin_expect(BUSTER_TAPE_CONVERSION_TARGET(from, to), 0) && BUSTER_TAPE_CONVERSION_SUSPECT(v, from, to, shape))
                {
                    tape_cc_conversion_check(cc, v, params[i], shape, BUSTER_TAPE_GATE_EVALUATED);
                }
                if (BUSTER_TAPE_POINTERS_DIFFER(v->type, params[i], from))
                {
                    tape_cc_qualifier_check(cc, v, params[i]);
                }
                else if (BUSTER_TAPE_ENUMS_DIFFER(v->type, params[i]))
                {
                    tape_cc_enum_conversion(cc, v->type, params[i]);
                }
            }
            simple = tape_class_in(from, BUSTER_TAPE_CLASSES_GP) && tape_class_in(to, BUSTER_TAPE_CLASSES_GP) && v->kind != TAPE_VALUE_FLAGS;
            from_classes[i] = (uint8_t)from;
            to_classes[i] = (uint8_t)to;
            const uint32_t amask = tape_cc_value_gp_mask(v);
            arg_masks[i] = amask;
            held |= amask;
        }
        static const uint32_t targets[7] = { 0, 1u << TAPE_RDI, (1u << TAPE_RDI) | (1u << TAPE_RSI), (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RDX),
                                             (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RDX) | (1u << TAPE_RCX),
                                             (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RDX) | (1u << TAPE_RCX) | (1u << TAPE_R8),
                                             (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RDX) | (1u << TAPE_RCX) | (1u << TAPE_R8) | (1u << TAPE_R9) };
        const bool counted = variadic || old_style;
        const uint32_t callee_conflict = callee_mask & (targets[argc] | (counted ? (1u << TAPE_RAX) : 0u));
        const bool callee_move_r11 = musttail_indexed || (callee_conflict != 0 && (callee->kind == TAPE_VALUE_REG || (callee->kind == TAPE_VALUE_IND && callee->index == 0)));
        const uint32_t eff_callee_mask = callee_move_r11 ? 0u : callee_mask;
        bool order_fwd = false;
        bool order_rev = false;
        if (simple && (callee_conflict == 0 || callee_move_r11))
        {
            if (((held & ~callee_conflict) & targets[argc]) == 0)
            {
                order_fwd = true;
            }
            else
            {
                uint32_t later = eff_callee_mask;
                bool fwd_ok = true;
                for (uint32_t k = argc; k > 0 && fwd_ok; k -= 1u)
                {
                    const uint32_t idx = k - 1u;
                    fwd_ok = (later & (1u << tape_arg_gp_regs[idx])) == 0;
                    later |= arg_masks[idx];
                }
                order_fwd = fwd_ok;
                if (!fwd_ok)
                {
                    uint32_t earlier = eff_callee_mask;
                    bool rev_ok = true;
                    for (uint32_t idx = 0; idx < argc && rev_ok; idx += 1u)
                    {
                        rev_ok = (earlier & (1u << tape_arg_gp_regs[idx])) == 0;
                        earlier |= arg_masks[idx];
                    }
                    order_rev = rev_ok;
                }
            }
        }
        if (order_fwd || order_rev)
        {
            if (__builtin_expect(musttail_indexed, 0))
            {
                // The indexed callee's value, before the arguments: no argument load holds r11 (it is no GP
                // temporary), and the tail jump below takes the callee there.
                tape_x_rm(cc, BUSTER_TAPE_X_W | 0x8b, TAPE_R11, callee, 0);
                callee->kind = TAPE_VALUE_REG;
                callee->reg = TAPE_R11;
                callee->index = 0;
                callee->disp = 0;
                callee->sym = 0;
                callee->flags = 0;
            }
            else if (callee_move_r11)
            {
                tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, callee->reg);
                callee->reg = TAPE_R11;
            }
            if (order_fwd)
            {
                for (uint32_t i = 0; i < argc; i += 1)
                {
                    tape_cc_load_arg_gp(cc, args + i, from_classes[i], to_classes[i], tape_arg_gp_regs[i]);
                }
            }
            else
            {
                for (uint32_t k = argc; k > 0; k -= 1u)
                {
                    const uint32_t i = k - 1u;
                    tape_cc_load_arg_gp(cc, args + i, from_classes[i], to_classes[i], tape_arg_gp_regs[i]);
                }
            }
            if (counted)
            {
                tape_x_rr(cc, 0x31, TAPE_RAX, TAPE_RAX);
            }
            if (__builtin_expect(cc->musttail != 0, 0) && tape_cc_tail_call(cc, callee, function_type, through_pointer))
            {
                // (The return's jump, tape_cc_musttail: its value below is the callee's, which nothing reads.)
            }
            else if (!through_pointer)
            {
                const TapeObjSym* const symbol = cc->compiled->syms + callee->sym;
                uint8_t* const p = cc->cp;
                p[0] = 0xe8;
                memset(p + 1, 0, 4);
                cc->cp = p + 5;
                if (cc->dead == 0)
                {
                    const uint32_t at = (uint32_t)(p + 1 - cc->text);
                    const uint32_t flags = symbol->flags;
                    if ((flags & BUSTER_TAPE_SYM_STATIC) != 0)
                    {
                        // A static function's call, defined yet or not: a fixup, which the unit's end patches, and the record of
                        // what calls it (tape_cc_unreached_end, #4590).
                        tape_object_fixup(cc->compiled, at, callee->sym);
                    }
                    else if ((flags & BUSTER_TAPE_SYM_DEFINED) != 0 && cc->direct_calls && symbol->section == TAPE_SECTION_TEXT)
                    {
                        const int32_t rel = (int32_t)((int64_t)symbol->value - ((int64_t)at + 4));
                        memcpy(p + 1, &rel, 4);
                        cc->compiled->syms[callee->sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
                    }
                    else
                    {
                        tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, at, callee->sym, -4, R_X86_64_PLT32);
                    }
                }
            }
            else if (callee->kind == TAPE_VALUE_REG)
            {
                tape_x_rr(cc, 0xff, 2, callee->reg);
            }
            else
            {
                tape_x_rm(cc, 0xff, 2, callee, 0);
            }
            cc->gp_free = BUSTER_TAPE_GP_TEMPS;
            cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
            cc->vtop = callee;
            *callee = (TapeValue){ .type = result_type, .kind = TAPE_VALUE_VOID };
            if (result_class != TAPE_CLASS_VOID)
            {
                callee->kind = TAPE_VALUE_REG;
                callee->reg = TAPE_RAX;
                callee->flags = (uint8_t)(tape_class_sizes[result_class] <= 4u ? BUSTER_TAPE_VALUE_DIRTY : 0);
                cc->gp_free &= ~(1u << TAPE_RAX);
            }
            return;
        }
    }
    if (!variadic && !old_style && cc->bail == NULL && !BUSTER_TAPE_STREAM && tape_cc_call_record_fast(cc, callee, args, argc, params, param_count, result_type, result_class, through_pointer, made_zeros))
    {
        return;
    }
    tape_cc_call_general(cc, callee, args, argc, function, params, param_count, result_type, result_class, variadic, old_style, through_pointer, made_zeros);
}

// General SysV ABI call path (floats, >6 args, register conflicts, records, stack args): kept out-of-line so the
// common <=6-GP-arg fast path in tape_cc_call has zero ZMM/vzeroupper pollution and no 2 KB TapeArg[64] stack frame (#3743).
static __attribute__((noinline)) void tape_cc_call_general(TapeCC* cc, TapeValue* callee, TapeValue* args, uint32_t argc, const TapeType* function, const uint32_t* params, uint32_t param_count, uint32_t result_type, uint32_t result_class, bool variadic, bool old_style, bool through_pointer, uint32_t made_zeros)
{
    // Where each argument goes.
    TapeArg places[BUSTER_TAPE_CALL_ARGS];
    uint32_t gp_used = 0;
    uint32_t xmm_used = 0;
    uint32_t stack_used = 0;
    int32_t result_slot = 0;
    int32_t result_address = 0;
    uint32_t result_align = 0;
    const bool result_memory = result_class == TAPE_CLASS_RECORD && function->inner != 0 && tape_cc_result_in_memory(cc, result_type);
    // The strictest alignment of an argument in memory past 16 bytes (a vector's, #4252), which rsp takes for the call.
    uint32_t stack_align = 16;
    if (result_class == TAPE_CLASS_RECORD)
    {
        const uint32_t size = tape_cc_size(cc, result_type);
        const uint32_t align = tape_cc_align(cc, result_type);
        if (__builtin_expect(result_memory && align > 16u, 0))
        {
            // A record aligned past the frame's 16 bytes that comes back in memory (one that holds vectors, #4252):
            // room for it at any 16-byte place, and its address, rounded up at the call, in a slot (the callee stores
            // to it as aligned as its type).
            result_slot = tape_cc_temp_slot(cc, (size + align - 16u + 15u) & ~15u, 16);
            result_address = tape_cc_temp_slot(cc, 8, 8);
            result_align = align;
        }
        else
        {
            result_slot = tape_cc_temp_slot(cc, (size + 15u) & ~15u, align < 16u ? 16u : align);
        }
        if (!tape_cc_type_complete(cc, result_type))
        {
            tape_cc_bail(cc, "a call that returns an incomplete record");
        }
    }
    if (result_memory)
    {
        gp_used = 1;
    }
    for (uint32_t i = 0; i < argc && cc->bail == NULL; i += 1)
    {
        TapeValue* const v = args + i;
        TapeArg* const place = places + i;
        uint32_t from = tape_cc_decay(cc, v);
        uint32_t to_type = v->type;
        if (i < param_count)
        {
            to_type = params[i];
        }
        else if (tape_class_in(from, BUSTER_TAPE_CLASSES_NARROW))
        {
            to_type = BUSTER_TAPE_T_INT;
        }
        else if (tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT))
        {
            // A float is passed as a double, and under #pragma clang fp eval_method(extended) a double as a long
            // double (tape_cc_fp_eval): clang promotes a float to a long double there, then to a double, its default
            // argument promotion.
            to_type = from == TAPE_CLASS_F32 ? BUSTER_TAPE_T_DOUBLE : (tape_cc_fp_eval(cc) == TAPE_CLASS_F80 ? BUSTER_TAPE_T_LDOUBLE : to_type);
        }
        uint32_t to = tape_cc_class(cc, to_type);
        if (__builtin_expect(i < param_count, 1) && BUSTER_TAPE_TYPES_DIFFER(v->type, params[i]))
        {
            const uint32_t shape = BUSTER_TAPE_ARGUMENT_SHAPE(made_zeros, i, v);
            if (__builtin_expect(BUSTER_TAPE_CONVERSION_TARGET(from, to), 0) && BUSTER_TAPE_CONVERSION_SUSPECT(v, from, to, shape))
            {
                tape_cc_conversion_check(cc, v, to_type, shape, BUSTER_TAPE_GATE_EVALUATED);
            }
            // (Against the parameter's own type: a transparent union's takes any of its members' types.)
            if (BUSTER_TAPE_POINTERS_DIFFER(v->type, params[i], from))
            {
                tape_cc_qualifier_check(cc, v, params[i]);
            }
            else if (BUSTER_TAPE_ENUMS_DIFFER(v->type, params[i]))
            {
                tape_cc_enum_conversion(cc, v->type, params[i]);
            }
        }
        if (v->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, v);
        }
        if (__builtin_expect(to == TAPE_CLASS_RECORD, 0) && (cc->types[to_type >> BUSTER_TAPE_TYPE_SHIFT].marks & BUSTER_TAPE_MARK_TRANSPARENT) != 0)
        {
            // A transparent union's, fixed or variadic: its first member's (c_tape_transparent.c, #4243).
            to_type = tape_cc_transparent_argument(cc, v, to_type);
            from = tape_cc_class(cc, v->type);
            to = tape_cc_class(cc, to_type);
        }
        memset(place, 0, sizeof(*place));
        place->reg2 = 0xff;
        bool bitint_wide = false;
        if (__builtin_expect((uint32_t)(to == TAPE_CLASS_BITINT) | (uint32_t)(from == TAPE_CLASS_BITINT), 0))
        {
            // (A _BitInt's: its container's value, c_tape_bitint.c, #4252; past 64 bits placed as tape_cc_bitint_wide_place
            // places it.)
            const bool wide_parameter = to == TAPE_CLASS_BITINT && tape_bitint_width(cc, to_type) > 64u;
            to_type = tape_cc_bitint_argument(cc, v, from, to, to_type);
            to = tape_cc_class(cc, to_type);
            from = tape_cc_class(cc, v->type);
            bitint_wide = wide_parameter && tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128);
        }
        if (__builtin_expect(bitint_wide, 0))
        {
            tape_cc_bitint_wide_place(cc, v, place, &gp_used, &stack_used);
            from = to;
        }
        else if (to == TAPE_CLASS_RECORD)
        {
            const TapeType* const record = cc->types + (to_type >> BUSTER_TAPE_TYPE_SHIFT);
            if (from != TAPE_CLASS_RECORD || !tape_cc_record_copy_compatible(cc, v->type, to_type) || (record->flags & BUSTER_TAPE_TYPE_COMPLETE) == 0)
            {
                tape_cc_bail(cc, "a record argument of another type");
                break;
            }
            if (tape_cc_argument_refused(cc, to_type, to))
            {
                tape_cc_bail(cc, "an argument of a type the path doesn't pass");
            }
            if (__builtin_expect(record->kind == TAPE_TYPE_VECTOR || tape_cc_record_holds_vector(cc, to_type), 0))
            {
                // A vector, or a record one's register takes whole, in the next vector register (c_tape_vector.c); past
                // the eighth, or a record of memory's class, on the stack at its own alignment (#4252).
                // (To a variadic function, a 16-byte one as to any, #4252: clang passes a wider one in memory there.)
                const uint32_t passed = tape_cc_vector_passed(cc, to_type);
                if (passed == BUSTER_TAPE_VECTOR_RECORD_OTHER || (variadic && passed != 16u) || old_style)
                {
                    tape_cc_bail(cc, "a vector argument the path doesn't pass (in a record of other classes, to a variadic function past 16 bytes)");
                }
                else if (passed != BUSTER_TAPE_VECTOR_RECORD_MEMORY && xmm_used < 8u)
                {
                    place->where = TAPE_ARG_VECTOR;
                    place->reg = (uint8_t)xmm_used++;
                }
                else
                {
                    const uint32_t align = record->align < 16u ? 16u : (record->align > 64u ? 64u : record->align);
                    place->where = TAPE_ARG_RECORD_STACK;
                    stack_used = (stack_used + align - 1u) & ~(align - 1u);
                    place->stack = stack_used;
                    stack_used += (record->size + 7u) & ~7u;
                    stack_align = align > stack_align ? align : stack_align;
                }
                continue;
            }
            uint32_t first = 0;
            uint32_t second = 0;
            const uint32_t skipped = tape_abi_registers(record->abi, &first, &second);
            const uint32_t need_gp = (first == BUSTER_TAPE_ABI_INTEGER) + (second == BUSTER_TAPE_ABI_INTEGER);
            const uint32_t need_xmm = (first == BUSTER_TAPE_ABI_SSE) + (second == BUSTER_TAPE_ABI_SSE);
            if (record->abi != BUSTER_TAPE_ABI_MEMORY && first == 0)
            {
                // A record of no class (an empty one, or one of unnamed bit-fields alone) is passed as nothing (#4694).
                place->where = TAPE_ARG_NONE;
            }
            else if (record->abi != BUSTER_TAPE_ABI_MEMORY && gp_used + need_gp <= 6u && xmm_used + need_xmm <= 8u)
            {
                place->where = TAPE_ARG_RECORD_REGS;
                place->reg_classes = (uint8_t)((first == BUSTER_TAPE_ABI_SSE) | ((second == BUSTER_TAPE_ABI_SSE) << 1));
                place->reg = (uint8_t)(first == BUSTER_TAPE_ABI_SSE ? xmm_used++ : tape_arg_gp_regs[gp_used++]);
                if (second != 0)
                {
                    place->reg2 = (uint8_t)(second == BUSTER_TAPE_ABI_SSE ? xmm_used++ : tape_arg_gp_regs[gp_used++]);
                }
                if ((record->size & 7u) != 0 || record->size > 16u || skipped != 0)
                {
                    // Loaded by whole eightbytes: from a copy that is that long, so the load reads nothing past the object.
                    // (Where the first eightbyte has no class, the second alone, from the copy's second, #4698.)
                    const int32_t slot = tape_cc_temp_slot(cc, 16, 8);
                    TapeValue copy = { .type = to_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                    tape_cc_copy_record(cc, &copy, v, record->size);
                    tape_cc_release(cc, v);
                    copy.disp += (int32_t)skipped;
                    *v = copy;
                }
            }
            else
            {
                place->where = TAPE_ARG_RECORD_STACK;
                const uint32_t align = record->align > 8u ? 16u : 8u;
                stack_used = (stack_used + align - 1u) & ~(align - 1u);
                place->stack = stack_used;
                stack_used += (record->size + 7u) & ~7u;
            }
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_COMPLEX))
        {
            if (!tape_class_in(from, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX))
            {
                tape_cc_bail(cc, "an argument of a type the path doesn't pass");
            }
            else
            {
                if (from != to)
                {
                    tape_cc_convert(cc, v, from, to_type);
                    from = to;
                }
                if (to == TAPE_CLASS_CF32 && xmm_used < 8u)
                {
                    place->where = TAPE_ARG_RECORD_REGS;
                    place->reg_classes = 1u;
                    place->reg = (uint8_t)xmm_used++;
                }
                else if (to == TAPE_CLASS_CF64 && xmm_used + 2u <= 8u)
                {
                    place->where = TAPE_ARG_RECORD_REGS;
                    place->reg_classes = 3u;
                    place->reg = (uint8_t)xmm_used++;
                    place->reg2 = (uint8_t)xmm_used++;
                }
                else
                {
                    place->where = TAPE_ARG_RECORD_STACK;
                    const uint32_t align = to == TAPE_CLASS_CF80 ? 16u : 8u;
                    stack_used = (stack_used + align - 1u) & ~(align - 1u);
                    place->stack = stack_used;
                    stack_used += tape_class_sizes[to];
                }
            }
        }
        else if (to == TAPE_CLASS_F80 && tape_class_in(from, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX | BUSTER_TAPE_CLASSES_WIDE128))
        {
            if (tape_class_in(from, BUSTER_TAPE_CLASSES_COMPLEX | BUSTER_TAPE_CLASSES_WIDE128))
            {
                tape_cc_convert(cc, v, from, BUSTER_TAPE_T_LDOUBLE);
                from = TAPE_CLASS_F80;
            }
            // A long double is passed in memory whatever registers are left: the x87 stack carries its value there
            // (the stores below), from whatever arithmetic type the argument has.
            place->where = TAPE_ARG_F80;
            stack_used = (stack_used + 15u) & ~15u;
            place->stack = stack_used;
            stack_used += 16;
        }
        else if (__builtin_expect(to == TAPE_CLASS_F128, 0) && tape_cc_f128_argument(cc, v, from, place, &xmm_used, &stack_used))
        {
            // A __float128: a vector register's 16 bytes (c_tape_f128.c).
            from = to;
        }
        else if (__builtin_expect(tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128), 0) && tape_cc_wide_argument(cc, v, from, to_type, place, &gp_used, &stack_used))
        {
            // A 128-bit integer: two eightbytes of a record's (c_tape_i128.c).
            from = to;
        }
        else if (to == TAPE_CLASS_F80 || to == TAPE_CLASS_UNSUPPORTED || !tape_class_in(to, BUSTER_TAPE_CLASSES_SCALAR) ||
                 !tape_class_in(from, BUSTER_TAPE_CLASSES_SCALAR | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX | BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_bail(cc, "an argument of a type the path doesn't pass");
        }
        else
        {
            if (from == TAPE_CLASS_F80 || tape_class_in(from, BUSTER_TAPE_CLASSES_COMPLEX | BUSTER_TAPE_CLASSES_WIDE128))
            {
                // A long double, a complex or a 128-bit integer (#4252) for a parameter of another scalar type:
                // converted first, as an assignment's value is.
                tape_cc_convert(cc, v, from, to_type);
                from = to;
                if (v->kind == TAPE_VALUE_FLAGS)
                {
                    tape_cc_flags_to_reg(cc, v);
                }
            }
            const bool to_float = tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT);
            const bool from_float = tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT);
            // Placement extends a narrow argument from its class to 32 bits. Convert it to the parameter's class first
            // so that extension uses the parameter's signedness and width.
            if (to_float != from_float || (from != to && (to_float || tape_class_in(to, BUSTER_TAPE_CLASSES_NARROW))))
            {
                tape_cc_convert(cc, v, from, to_type);
                from = to;
                if (v->kind == TAPE_VALUE_FLAGS)
                {
                    tape_cc_flags_to_reg(cc, v);
                }
            }
            if (to_float)
            {
                if (xmm_used < 8u)
                {
                    place->where = TAPE_ARG_XMM;
                    place->reg = (uint8_t)xmm_used++;
                }
                else
                {
                    place->where = TAPE_ARG_STACK;
                    place->stack = stack_used;
                    stack_used += 8;
                }
            }
            else if (gp_used < 6u)
            {
                place->where = TAPE_ARG_GP;
                place->reg = tape_arg_gp_regs[gp_used++];
            }
            else
            {
                place->where = TAPE_ARG_STACK;
                place->stack = stack_used;
                stack_used += 8;
            }
        }
        place->from = (uint8_t)from;
        place->to = (uint8_t)(tape_class_in(to, BUSTER_TAPE_CLASSES_NARROW) ? (uint32_t)TAPE_CLASS_I32 : to);
    }
    stack_used = (stack_used + 15u) & ~15u;
    if (stack_used > cc->out_args_max)
    {
        cc->out_args_max = stack_used;
    }

    int32_t stack_saved = 0;
    if (__builtin_expect(stack_align > 16u, 0) && cc->bail == NULL)
    {
        // rsp kept in a slot and aligned down for the call: the arguments' room is the frame's still, lower by less
        // than the alignment (nothing of the frame is below rsp).
        stack_saved = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RSP, TAPE_RBP, stack_saved);
        tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_RSP, -(int32_t)stack_align, true);
    }
    if (cc->bail == NULL)
    {
        // The stack arguments first: each a store at [rsp + its offset].
        for (uint32_t i = 0; i < argc; i += 1)
        {
            TapeValue* const v = args + i;
            const TapeArg* const place = places + i;
            TapeValue target = { .type = v->type, .kind = TAPE_VALUE_IND, .reg = TAPE_RSP, .disp = (int32_t)place->stack };
            if (place->where == TAPE_ARG_STACK)
            {
                if (tape_class_in(place->to, BUSTER_TAPE_CLASSES_FLOAT))
                {
                    target.type = tape_class_types[place->to];
                    tape_cc_store(cc, &target, v);
                }
                else
                {
                    // Eight bytes whatever the parameter's width.
                    if (v->kind == TAPE_VALUE_IMM && v->imm == (int64_t)(int32_t)v->imm)
                    {
                        tape_x_mov_mi(cc, &target, (int32_t)v->imm, 8);
                    }
                    else
                    {
                        TapeValue copy = *v;
                        tape_cc_load_into(cc, &copy, place->from, tape_class_in(place->from, BUSTER_TAPE_CLASSES_SIGNED) ? TAPE_CLASS_I64 : TAPE_CLASS_U64, TAPE_R11);
                        tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, &target, 0);
                    }
                }
                v->kind = TAPE_VALUE_VOID;
            }
            else if (place->where == TAPE_ARG_RECORD_STACK)
            {
                tape_cc_copy_record(cc, &target, v, tape_cc_size(cc, v->type));
                tape_cc_release(cc, v);
                v->kind = TAPE_VALUE_VOID;
            }
            else if (place->where == TAPE_ARG_F80)
            {
                tape_cc_f80_push(cc, v, place->from);
                tape_x_rb(cc, 0xdb, 7, TAPE_RSP, (int32_t)place->stack);
            }
            else if (__builtin_expect(place->where == TAPE_ARG_NONE, 0))
            {
                tape_cc_release(cc, v);
                v->kind = TAPE_VALUE_VOID;
            }
        }

        // The register arguments, each loaded once no other waiting value is in its register; a cycle is broken by
        // a value leaving its register for a slot.
        uint64_t pending = 0;
        for (uint32_t i = 0; i < argc; i += 1)
        {
            if (places[i].where <= TAPE_ARG_VECTOR)
            {
                pending |= UINT64_C(1) << i;
            }
        }
        // A callee in rax can't stay there under a count of vector registers, nor one in rdi under a result's address.
        if (((variadic || old_style) && (tape_cc_value_gp_mask(callee) & (1u << TAPE_RAX)) != 0) || (result_memory && (tape_cc_value_gp_mask(callee) & (1u << TAPE_RDI)) != 0))
        {
            tape_cc_spill_value(cc, callee);
        }
        while (pending != 0)
        {
            uint32_t gp_busy = tape_cc_value_gp_mask(callee);
            uint32_t xmm_busy = 0;
            for (uint64_t rest = pending; rest != 0; rest &= rest - 1u)
            {
                const uint32_t i = (uint32_t)__builtin_ctzll(rest);
                places[i].gp_mask = tape_cc_value_gp_mask(args + i);
                places[i].xmm_mask = args[i].kind == TAPE_VALUE_XMM ? 1u << args[i].reg : 0u;
                gp_busy |= places[i].gp_mask;
                xmm_busy |= places[i].xmm_mask;
            }
            bool progressed = false;
            for (uint64_t rest = pending; rest != 0; rest &= rest - 1u)
            {
                const uint32_t i = (uint32_t)__builtin_ctzll(rest);
                TapeValue* const v = args + i;
                TapeArg* const place = places + i;
                const uint32_t others_gp = gp_busy & ~place->gp_mask;
                const uint32_t others_xmm = xmm_busy & ~place->xmm_mask;
                bool placed = false;
                if (place->where == TAPE_ARG_GP)
                {
                    if (((others_gp >> place->reg) & 1u) == 0)
                    {
                        tape_cc_load_into(cc, v, place->from, place->to, place->reg);
                        placed = true;
                    }
                }
                else if (place->where == TAPE_ARG_XMM)
                {
                    if (((others_xmm >> place->reg) & 1u) == 0)
                    {
                        if (v->kind == TAPE_VALUE_XMM)
                        {
                            if (v->reg != place->reg)
                            {
                                tape_x_rr(cc, 0x28 | BUSTER_TAPE_X_0F, place->reg, v->reg);
                            }
                            cc->xmm_free |= 1u << v->reg;
                        }
                        else if (v->kind == TAPE_VALUE_IMM)
                        {
                            // Made in the argument's own register.
                            TapeValue copy = *v;
                            const uint32_t saved = cc->xmm_free;
                            cc->xmm_free = 1u << place->reg;
                            tape_cc_to_xmm(cc, &copy, place->to);
                            cc->xmm_free = saved;
                        }
                        else
                        {
                            if (v->kind == TAPE_VALUE_IND_SLOT)
                            {
                                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, (int32_t)v->sym);
                                v->kind = TAPE_VALUE_IND;
                                v->reg = TAPE_R11;
                                v->index = 0;
                            }
                            tape_x_rm(cc, tape_x_load_ops[place->to], place->reg, v, 0);
                            tape_cc_release(cc, v);
                        }
                        placed = true;
                    }
                }
                else if (__builtin_expect(place->where == TAPE_ARG_VECTOR, 0))
                {
                    if (((others_xmm >> place->reg) & 1u) == 0)
                    {
                        tape_cc_vector_arg_load(cc, v, place->reg);
                        placed = true;
                    }
                }
                else
                {
                    // A record's eightbytes: both registers must be free of the others' values.
                    const bool first_xmm = (place->reg_classes & 1u) != 0;
                    const bool second_xmm = (place->reg_classes & 2u) != 0;
                    const bool blocked = (((first_xmm ? others_xmm : others_gp) >> place->reg) & 1u) != 0;
                    const bool blocked2 = place->reg2 != 0xff && (((second_xmm ? others_xmm : others_gp) >> place->reg2) & 1u) != 0;
                    if (!blocked && !blocked2)
                    {
                        // Its address in r11, so that the first load can't lose the second's base.
                        if (v->kind == TAPE_VALUE_IND_SLOT)
                        {
                            tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, (int32_t)v->sym);
                            if (v->disp != 0)
                            {
                                tape_x_alu_ri(cc, TAPE_ALU_ADD, TAPE_R11, v->disp, true);
                            }
                        }
                        else
                        {
                            tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, v, 0);
                            tape_cc_release(cc, v);
                        }
                        // Whole eightbytes: the object is 8 or 16 bytes, or the copy made for it above is 16. (A load
                        // sized by what is left of the record, 4 bytes under 8, lost the bytes past them: a 13-byte
                        // record's last.)
                        if (first_xmm)
                        {
                            tape_x_rb(cc, 0x10u | BUSTER_TAPE_X_F2 | BUSTER_TAPE_X_0F, place->reg, TAPE_R11, 0);
                        }
                        else
                        {
                            tape_x_rb(cc, 0x8bu | BUSTER_TAPE_X_W, place->reg, TAPE_R11, 0);
                        }
                        if (place->reg2 != 0xff)
                        {
                            if (second_xmm)
                            {
                                tape_x_rb(cc, 0x10u | BUSTER_TAPE_X_F2 | BUSTER_TAPE_X_0F, place->reg2, TAPE_R11, 8);
                            }
                            else
                            {
                                tape_x_rb(cc, 0x8bu | BUSTER_TAPE_X_W, place->reg2, TAPE_R11, 8);
                            }
                        }
                        placed = true;
                    }
                }
                if (placed)
                {
                    pending &= ~(UINT64_C(1) << i);
                    v->kind = TAPE_VALUE_VOID;
                    gp_busy &= ~place->gp_mask;
                    xmm_busy &= ~place->xmm_mask;
                    progressed = true;
                }
            }
            if (!progressed && cc->dead != 0)
            {
                // In code that isn't kept a spill moves nothing (the registers are only lent, tape_cc_spill_value),
                // so the cycle would stay for ever. The waiting arguments are this call's own, made in the same
                // unkept code (a call's parentheses close inside it or outside it): they are dropped.
                for (uint64_t rest = pending; rest != 0; rest &= rest - 1u)
                {
                    const uint32_t i = (uint32_t)__builtin_ctzll(rest);
                    tape_cc_release(cc, args + i);
                    args[i].kind = TAPE_VALUE_VOID;
                }
                pending = 0;
            }
            else if (!progressed)
            {
                // A cycle: the first waiting value that holds a register gives it up.
                bool broken = false;
                if (tape_cc_value_gp_mask(callee) != 0)
                {
                    tape_cc_spill_value(cc, callee);
                    broken = true;
                }
                for (uint64_t rest = pending; rest != 0 && !broken; rest &= rest - 1u)
                {
                    const uint32_t i = (uint32_t)__builtin_ctzll(rest);
                    if (places[i].gp_mask != 0)
                    {
                        tape_cc_spill_value(cc, args + i);
                        broken = true;
                    }
                    else if (places[i].xmm_mask != 0)
                    {
                        tape_cc_spill_xmm_value(cc, args + i);
                        broken = true;
                    }
                }
                if (!broken)
                {
                    tape_cc_bail(cc, "a call's arguments the path can't place");
                    pending = 0;
                }
            }
        }

        if (__builtin_expect(result_align != 0, 0))
        {
            tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_RDI, TAPE_RBP, result_slot + (int32_t)result_align - 1);
            tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_RDI, -(int32_t)result_align, true);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RDI, TAPE_RBP, result_address);
        }
        else if (result_memory)
        {
            tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_RDI, TAPE_RBP, result_slot);
        }
        if (variadic || old_style)
        {
            tape_x_mov_ri(cc, TAPE_RAX, xmm_used, false);
        }

        // The call itself.
        if (!through_pointer && callee->kind == TAPE_VALUE_GLOBAL)
        {
            const TapeObjSym* const symbol = cc->compiled->syms + callee->sym;
            uint8_t* const p = cc->cp;
            p[0] = 0xe8;
            memset(p + 1, 0, 4);
            cc->cp = p + 5;
            if (cc->dead == 0)
            {
                const uint32_t at = (uint32_t)(p + 1 - cc->text);
                if ((symbol->flags & BUSTER_TAPE_SYM_STATIC) != 0 || (!cc->pic && (symbol->flags & BUSTER_TAPE_SYM_DEFINED) != 0))
                {
                    if ((symbol->flags & BUSTER_TAPE_SYM_STATIC) != 0)
                    {
                        tape_object_fixup(cc->compiled, at, callee->sym);
                    }
                    else if ((symbol->flags & BUSTER_TAPE_SYM_DEFINED) != 0 && cc->function_section == 0 && symbol->section == TAPE_SECTION_TEXT)
                    {
                        const int32_t rel = (int32_t)((int64_t)symbol->value - ((int64_t)at + 4));
                        memcpy(p + 1, &rel, 4);
                        cc->compiled->syms[callee->sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
                    }
                    else
                    {
                        tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, at, callee->sym, -4, R_X86_64_PLT32);
                    }
                }
                else
                {
                    tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, at, callee->sym, -4, R_X86_64_PLT32);
                }
            }
        }
        else if (!through_pointer && callee->kind == TAPE_VALUE_IND_SLOT)
        {
            // (*p)(...) whose pointer left its register for a slot.
            tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, (int32_t)callee->sym);
            if (callee->disp != 0)
            {
                tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, TAPE_R11, callee->disp);
            }
            tape_x_rr(cc, 0xff, 2, TAPE_R11);
        }
        else if (!through_pointer && callee->kind == TAPE_VALUE_IND)
        {
            // (*p)(...): the function at the address reg + disp.
            if (callee->disp != 0 || callee->index != 0)
            {
                tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, callee, 0);
                tape_x_rr(cc, 0xff, 2, TAPE_R11);
            }
            else
            {
                tape_x_rr(cc, 0xff, 2, callee->reg);
            }
        }
        else if (through_pointer)
        {
            switch (callee->kind)
            {
                case TAPE_VALUE_LOCAL:
                case TAPE_VALUE_GLOBAL:
                case TAPE_VALUE_IND:
                    tape_x_rm(cc, 0xff, 2, callee, 0);
                    break;
                case TAPE_VALUE_IND_SLOT:
                    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, (int32_t)callee->sym);
                    tape_x_rb(cc, 0xff, 2, TAPE_R11, callee->disp);
                    break;
                case TAPE_VALUE_REG:
                    tape_x_rr(cc, 0xff, 2, callee->reg);
                    break;
                case TAPE_VALUE_REG_DISP:
                    tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, callee->reg, callee->disp);
                    tape_x_rr(cc, 0xff, 2, TAPE_R11);
                    break;
                case TAPE_VALUE_ADDR_GLOBAL:
                {
                    uint8_t* const p = cc->cp;
                    p[0] = 0xe8;
                    memset(p + 1, 0, 4);
                    cc->cp = p + 5;
                    if (cc->dead == 0)
                    {
                        tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, (uint64_t)(p + 1 - cc->text), callee->sym, (int64_t)callee->disp - 4, R_X86_64_PLT32);
                    }
                    break;
                }
                case TAPE_VALUE_IMM:
                    tape_x_mov_ri(cc, TAPE_R11, callee->imm, true);
                    tape_x_rr(cc, 0xff, 2, TAPE_R11);
                    break;
                default: tape_cc_bail(cc, "a call through a value the path doesn't call"); break;
            }
        }
        else
        {
            tape_cc_bail(cc, "a call of a function value the path doesn't call");
        }
    }
    if (__builtin_expect(stack_align > 16u, 0) && cc->bail == NULL)
    {
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RSP, TAPE_RBP, stack_saved);
    }

    // Every temporary is free again; the result takes its register.
    cc->gp_free = BUSTER_TAPE_GP_TEMPS;
    cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
    cc->vtop = callee;
    *callee = (TapeValue){ .type = result_type, .kind = TAPE_VALUE_VOID };
    if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP))
    {
        callee->kind = TAPE_VALUE_REG;
        callee->reg = TAPE_RAX;
        callee->flags = (uint8_t)(tape_class_sizes[result_class] <= 4u ? BUSTER_TAPE_VALUE_DIRTY : 0);
        cc->gp_free &= ~(1u << TAPE_RAX);
    }
    else if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_FLOAT))
    {
        callee->kind = TAPE_VALUE_XMM;
        callee->reg = 0;
        cc->xmm_free &= ~1u;
    }
    else if (result_class == TAPE_CLASS_F80)
    {
        // A long double comes back on the x87 stack: popped into the frame at once, used or not.
        tape_cc_f80_pop_temp(cc, callee);
        callee->type = result_type;
    }
    else if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_wide_result(cc, callee, result_type);
    }
    else if (__builtin_expect(result_class == TAPE_CLASS_BITINT, 0))
    {
        tape_cc_bitint_result(cc, callee, result_type);
    }
    else if (result_class == TAPE_CLASS_F128)
    {
        tape_cc_f128_result(cc, callee);
        callee->type = result_type;
    }
    else if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_COMPLEX))
    {
        tape_cc_complex_call_result(cc, callee, result_class, result_type);
    }
    else if (result_class == TAPE_CLASS_RECORD)
    {
        callee->kind = TAPE_VALUE_LOCAL;
        callee->reg = TAPE_RBP;
        callee->disp = result_slot;
        if (__builtin_expect(result_align != 0, 0))
        {
            *callee = (TapeValue){ .type = result_type, .kind = TAPE_VALUE_IND_SLOT, .sym = (uint32_t)result_address };
        }
        // (A record that is no object, #3820; a vector's value is its own.)
        callee->flags = cc->types[result_type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_VECTOR ? 0u : BUSTER_TAPE_VALUE_TEMPORARY;
        if (__builtin_expect(cc->types[result_type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_VECTOR, 0))
        {
            if (cc->bail == NULL)
            {
                tape_cc_vector_result(cc, result_type, result_slot);
            }
        }
        else if (tape_cc_record_holds_vector(cc, result_type) && tape_cc_vector_record(cc, result_type) != BUSTER_TAPE_VECTOR_RECORD_MEMORY)
        {
            // One a vector register returns whole (#4252), or a 16-byte one of other classes.
            if (tape_cc_vector_record(cc, result_type) == BUSTER_TAPE_VECTOR_RECORD_OTHER)
            {
                tape_cc_bail(cc, "a call that returns a record that holds a vector and isn't returned as one or in memory");
            }
            else if (cc->bail == NULL)
            {
                tape_cc_vector_result(cc, result_type, result_slot);
            }
        }
        else if ((cc->types[result_type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_X87) != 0 && cc->bail == NULL)
        {
            // Long doubles alone, 16 bytes (#4252): the first from the x87 stack, popped into the slot (fstp tbyte).
            tape_x_rb(cc, 0xdb, 7, TAPE_RBP, result_slot);
        }
        else if (!result_memory && cc->bail == NULL)
        {
            // The record's eightbytes from rax and rdx, xmm0 and xmm1, into its slot (which is 16 bytes or more).
            // (An eightbyte of no class comes back in none: a record of none, nothing; one whose first has none, its
            // second in rax or xmm0, #4694, #4698.)
            const uint32_t abi = cc->types[result_type >> BUSTER_TAPE_TYPE_SHIFT].abi;
            uint32_t first = 0;
            uint32_t second = 0;
            const int32_t at = result_slot + (int32_t)tape_abi_registers(abi, &first, &second);
            if (first == BUSTER_TAPE_ABI_SSE)
            {
                tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, TAPE_RBP, at);
            }
            else if (first != 0)
            {
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, at);
            }
            if (second == BUSTER_TAPE_ABI_SSE)
            {
                tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, first == BUSTER_TAPE_ABI_SSE ? 1u : 0u, TAPE_RBP, at + 8);
            }
            else if (second != 0)
            {
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, first == BUSTER_TAPE_ABI_INTEGER ? TAPE_RDX : TAPE_RAX, TAPE_RBP, at + 8);
            }
        }
    }
}

// va_arg(ap, type): the next argument as an object in memory. `ap` is the top value.
// va_arg of a record passed in registers (two eightbytes at most, each INTEGER or SSE, or a first of no class): from the register save area
// while the registers it needs are left there (each eightbyte from its own class's area), else from the overflow
// area; either way into a temporary, which becomes the value.
static __attribute__((noinline, cold)) void tape_cc_va_arg_record(TapeCC* cc, TapeValue* ap, uint32_t type)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    // (A 128-bit integer is two INTEGER eightbytes, c_tape_i128.c.)
    const bool wide = tape_class_in(tape_cc_class(cc, type), BUSTER_TAPE_CLASSES_WIDE128);
    const uint32_t classes[2] = { wide ? BUSTER_TAPE_ABI_INTEGER : tape_abi_eightbyte(record->abi, 0), wide ? BUSTER_TAPE_ABI_INTEGER : tape_abi_eightbyte(record->abi, 1) };
    const uint32_t need_gp = (classes[0] == BUSTER_TAPE_ABI_INTEGER) + (classes[1] == BUSTER_TAPE_ABI_INTEGER);
    const uint32_t need_sse = (classes[0] == BUSTER_TAPE_ABI_SSE) + (classes[1] == BUSTER_TAPE_ABI_SSE);
    const uint32_t eightbytes = classes[1] != 0 ? 2u : 1u;
    const int32_t slot = tape_cc_temp_slot(cc, 16, 8);
    tape_cc_to_reg(cc, ap, TAPE_CLASS_PTR);
    const uint32_t list = ap->reg;
    const uint32_t reg = tape_cc_gp_alloc(cc);
    // The registers it needs are all left, or it is on the stack.
    uint32_t overflow = 0;
    if (need_gp != 0)
    {
        tape_x_rb(cc, 0x8b, TAPE_R11, list, 0);
        tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_R11, (int32_t)(48u - 8u * need_gp), false);
        overflow = tape_cc_jump_if(cc, TAPE_CC_A, overflow);
    }
    if (need_sse != 0)
    {
        tape_x_rb(cc, 0x8b, TAPE_R11, list, 4);
        tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_R11, (int32_t)(176u - 16u * need_sse), false);
        overflow = tape_cc_jump_if(cc, TAPE_CC_A, overflow);
    }
    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, list, 16);
    // (An eightbyte of no class, a first one's, #4252: clang fetches the second alone, at its offset in the record, and
    // leaves the first's bytes, padding, as they were; from the overflow area both come, the record's extent.)
    for (uint32_t i = 0; i < eightbytes; i += 1)
    {
        if (classes[i] != 0)
        {
            // r11 = save area + the class's offset; the eightbyte through it to the slot; the offset moves on.
            const bool sse = classes[i] == BUSTER_TAPE_ABI_SSE;
            const int32_t offset_at = sse ? 4 : 0;
            tape_x_rb(cc, 0x8b, TAPE_R11, list, offset_at);
            tape_x_rr(cc, 0x03 | BUSTER_TAPE_X_W, TAPE_R11, reg);
            tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_R11, 0);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot + 8 * (int32_t)i);
            const TapeValue counter = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IND, .reg = (uint8_t)list, .disp = offset_at };
            tape_x_alu_mi(cc, TAPE_ALU_ADD, &counter, sse ? 16 : 8, 4);
        }
    }
    const uint32_t done = tape_cc_jump(cc, 0);
    tape_cc_patch_chain(cc, overflow, tape_cc_here(cc));
    // The overflow area follows the record's stack alignment and complete extent, including a tail-padding
    // eightbyte whose ABI class is empty. The register-save route above consumes only its occupied classes.
    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, list, 8);
    if (tape_cc_align(cc, type) > 8u)
    {
        tape_x_alu_ri(cc, TAPE_ALU_ADD, reg, 15, true);
        tape_x_alu_ri(cc, TAPE_ALU_AND, reg, -16, true);
    }
    for (uint32_t i = 0; i < eightbytes; i += 1)
    {
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, reg, 8 * (int32_t)i);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot + 8 * (int32_t)i);
    }
    const uint32_t stack_size = (tape_cc_size(cc, type) + 7u) & ~7u;
    tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, reg, (int32_t)stack_size);
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, list, 8);
    tape_cc_patch_chain(cc, done, tape_cc_here(cc));
    cc->gp_free |= (1u << list) | (1u << reg);
    *ap = (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
}

// va_arg of a 16-byte vector, or of a record a vector register holds whole (tape_cc_vector_passed's 16, #4252:
// c_builtin_varargs_lower_test.c's CBuiltinVaTestVector): the register save area's next vector slot, its 16 bytes,
// while one is left; else the overflow area's next 16 bytes at their alignment; either way into a temporary.
static __attribute__((noinline, cold)) void tape_cc_va_arg_vector(TapeCC* cc, TapeValue* ap, uint32_t type)
{
    const uint32_t W = BUSTER_TAPE_X_W;
    const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
    tape_cc_to_reg(cc, ap, TAPE_CLASS_PTR);
    const uint32_t list = ap->reg;
    const uint32_t reg = tape_cc_gp_alloc(cc);
    // r11 = fp_offset; past 160 no vector slot is left: r11 = save area + it.
    tape_x_rb(cc, 0x8b, TAPE_R11, list, 4);
    tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_R11, 160, false);
    const uint32_t overflow = tape_cc_jump_if(cc, TAPE_CC_A, 0);
    tape_x_rb(cc, 0x03 | W, TAPE_R11, list, 16);
    tape_x_rb(cc, 0x8b | W, reg, TAPE_R11, 0);
    tape_x_rb(cc, 0x89 | W, reg, TAPE_RBP, slot);
    tape_x_rb(cc, 0x8b | W, reg, TAPE_R11, 8);
    tape_x_rb(cc, 0x89 | W, reg, TAPE_RBP, slot + 8);
    const TapeValue counter = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IND, .reg = (uint8_t)list, .disp = 4 };
    tape_x_alu_mi(cc, TAPE_ALU_ADD, &counter, 16, 4);
    const uint32_t done = tape_cc_jump(cc, 0);
    tape_cc_patch_chain(cc, overflow, tape_cc_here(cc));
    // r11 = the overflow area rounded up to 16; its 16 bytes; it moves past them.
    tape_x_rb(cc, 0x8b | W, TAPE_R11, list, 8);
    tape_x_alu_ri(cc, TAPE_ALU_ADD, TAPE_R11, 15, true);
    tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_R11, -16, true);
    tape_x_rb(cc, 0x8b | W, reg, TAPE_R11, 0);
    tape_x_rb(cc, 0x89 | W, reg, TAPE_RBP, slot);
    tape_x_rb(cc, 0x8b | W, reg, TAPE_R11, 8);
    tape_x_rb(cc, 0x89 | W, reg, TAPE_RBP, slot + 8);
    tape_x_alu_ri(cc, TAPE_ALU_ADD, TAPE_R11, 16, true);
    tape_x_rb(cc, 0x89 | W, TAPE_R11, list, 8);
    tape_cc_patch_chain(cc, done, tape_cc_here(cc));
    cc->gp_free |= (1u << list) | (1u << reg);
    *ap = (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
}

static void tape_cc_va_arg_value(TapeCC* cc, TapeValue* ap, uint32_t type, uint32_t written)
{
    const uint32_t cls = tape_cc_class(cc, type);
    const uint32_t ap_class = tape_cc_decay(cc, ap);
    const bool in_xmm = cls == TAPE_CLASS_F64 || cls == TAPE_CLASS_F32;
    // What is passed in memory comes from the overflow area alone: a record of memory's class, a long double.
    const bool in_memory = cls == TAPE_CLASS_F80 || (cls == TAPE_CLASS_RECORD && cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].abi == BUSTER_TAPE_ABI_MEMORY);
    const bool list = ap_class == TAPE_CLASS_PTR && (tape_cc_unqualified(ap->type) & ~BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == BUSTER_TAPE_TYPE(TAPE_BASIC_VA_TAG) + 1u;
    // Clang's -Wvarargs (#4858): a float, a _Bool, a small integer or an enumeration of one (their classes), or an
    // array type, of the type as written: a transparent union's first-member class doesn't promote it, as clang
    // doesn't warn there either. The path prints none: the unit leaves where the command turns it on, and stays
    // where it turns it off (BUSTER_C_TAPE_QUIET_VARARGS).
    const uint32_t plain = tape_cc_unqualified(written);
    const uint32_t written_class = tape_cc_class(cc, written);
    const bool varargs = tape_cc_transparent_first(cc, plain) == plain &&
                         (written_class == TAPE_CLASS_F32 || written_class == TAPE_CLASS_BOOL || written_class == TAPE_CLASS_I8 ||
                          written_class == TAPE_CLASS_U8 || written_class == TAPE_CLASS_I16 || written_class == TAPE_CLASS_U16 ||
                          cc->types[written >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_ARRAY);
    if (list && varargs && tape_cc_type_complete(cc, type))
    {
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_VARARGS, "va_arg of a promotable or array type (-Wvarargs)");
    }
    // (A pointer of another type is clang's error, #3820: a va_list, or a parameter of its type, decays to a pointer to
    // its one record.)
    if (!list)
    {
        tape_cc_bail(cc, "va_arg of something that isn't a va_list");
    }
    else if (cls == TAPE_CLASS_F128)
    {
        tape_cc_f128_va_arg(cc, ap);
        ap->type = type;
    }
    else if (!tape_cc_type_complete(cc, type))
    {
        // (clang's error, #4719 and #4720.)
        tape_cc_bail(cc, "va_arg of an incomplete type");
    }
    else if (cls == TAPE_CLASS_RECORD && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_VECTOR || tape_cc_record_holds_vector(cc, type)) &&
             !tape_cc_argument_refused(cc, type, cls) && tape_cc_vector_passed(cc, type) == 16u)
    {
        tape_cc_va_arg_vector(cc, ap, type);
    }
    else if (!(tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR | BUSTER_TAPE_CLASSES_WIDE128) || cls == TAPE_CLASS_RECORD || cls == TAPE_CLASS_F80) || tape_cc_argument_refused(cc, type, cls) ||
             (cls == TAPE_CLASS_RECORD && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_VECTOR || tape_cc_record_holds_vector(cc, type))))
    {
        tape_cc_bail(cc, "va_arg of a type the path doesn't fetch (a vector, a record whose classes the path doesn't decide)");
    }
    else if (cls == TAPE_CLASS_RECORD && cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].abi != BUSTER_TAPE_ABI_MEMORY &&
             tape_abi_eightbyte(cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].abi, 0) == 0 && tape_abi_eightbyte(cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].abi, 1) == 0)
    {
        // (A record of no class, #4694: clang fetches nothing. Rare. One whose first eightbyte alone has none is
        // tape_cc_va_arg_record's, #4252.)
        tape_cc_bail(cc, "va_arg of a record of no class");
    }
    else if ((cls == TAPE_CLASS_RECORD && cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].abi != BUSTER_TAPE_ABI_MEMORY) || tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_va_arg_record(cc, ap, type);
    }
    else
    {
        tape_cc_to_reg(cc, ap, TAPE_CLASS_PTR);
        const uint32_t list = ap->reg;
        const uint32_t reg = tape_cc_gp_alloc(cc);
        uint32_t done = 0;
        if (!in_memory)
        {
            // From the register save area while the offset is below its end; else from the overflow area.
            const int32_t offset_at = in_xmm ? 4 : 0;
            tape_x_rb(cc, 0x8b, TAPE_R11, list, offset_at);
            tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_R11, in_xmm ? 176 : 48, false);
            const uint32_t overflow = tape_cc_jump_if(cc, TAPE_CC_AE, 0);
            tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, list, 16);
            tape_x_rr(cc, 0x01 | BUSTER_TAPE_X_W, TAPE_R11, reg);
            const TapeValue counter = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IND, .reg = (uint8_t)list, .disp = offset_at };
            tape_x_alu_mi(cc, TAPE_ALU_ADD, &counter, in_xmm ? 16 : 8, 4);
            done = tape_cc_jump(cc, 0);
            tape_cc_patch_chain(cc, overflow, tape_cc_here(cc));
        }
        const uint32_t size = in_memory ? (tape_cc_size(cc, type) + 7u) & ~7u : 8u;
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, list, 8);
        if (in_memory && tape_cc_align(cc, type) > 8u)
        {
            tape_x_alu_ri(cc, TAPE_ALU_ADD, reg, 15, true);
            tape_x_alu_ri(cc, TAPE_ALU_AND, reg, -16, true);
        }
        tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, reg, (int32_t)size);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, list, 8);
        tape_cc_patch_chain(cc, done, tape_cc_here(cc));
        cc->gp_free |= 1u << list;
        ap->kind = TAPE_VALUE_IND;
        ap->reg = (uint8_t)reg;
        ap->index = 0;
        ap->flags = 0;
        ap->disp = 0;
        ap->sym = 0;
        ap->type = type;
    }
}

// va_arg(ap, type): a transparent union's fetched as its first member's, whose object the union's then is (clang's
// useFirstFieldIfTransparentUnion, c_tape_transparent.c, #4243).
static void tape_cc_va_arg(TapeCC* cc, TapeValue* ap, uint32_t type)
{
    const uint32_t fetched = tape_cc_class(cc, type) == TAPE_CLASS_RECORD ? tape_cc_transparent_first(cc, type) : type;
    tape_cc_va_arg_value(cc, ap, fetched, type);
    if (fetched != type && cc->bail == NULL)
    {
        ap->type = type;
    }
}

// popcount's bits counted in `reg` by halves, nibbles and a multiply (no popcnt: the code runs where SSE2 is all
// there is, as clang's for the same options would). r11 holds the 64-bit masks.
static void tape_cc_popcount(TapeCC* cc, uint32_t reg, bool wide)
{
    const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
    const uint32_t t = tape_cc_gp_alloc(cc);
    static const uint64_t masks[4] = { UINT64_C(0x5555555555555555), UINT64_C(0x3333333333333333), UINT64_C(0x0f0f0f0f0f0f0f0f), UINT64_C(0x0101010101010101) };
    // t = x >> 1 & 0x55..; x -= t
    tape_x_rr(cc, 0x8b | w, t, reg);
    tape_x_rr(cc, 0xc1 | w, 5, t);
    tape_x_imm8(cc, 1);
    tape_x_mov_ri(cc, TAPE_R11, wide ? (int64_t)masks[0] : (int64_t)(uint32_t)masks[0], false);
    tape_x_rr(cc, 0x23 | w, t, TAPE_R11);
    tape_x_rr(cc, 0x2b | w, reg, t);
    // x = (x & 0x33..) + (x >> 2 & 0x33..)
    tape_x_mov_ri(cc, TAPE_R11, wide ? (int64_t)masks[1] : (int64_t)(uint32_t)masks[1], false);
    tape_x_rr(cc, 0x8b | w, t, reg);
    tape_x_rr(cc, 0x23 | w, t, TAPE_R11);
    tape_x_rr(cc, 0xc1 | w, 5, reg);
    tape_x_imm8(cc, 2);
    tape_x_rr(cc, 0x23 | w, reg, TAPE_R11);
    tape_x_rr(cc, 0x03 | w, reg, t);
    // x = (x + (x >> 4)) & 0x0f..
    tape_x_rr(cc, 0x8b | w, t, reg);
    tape_x_rr(cc, 0xc1 | w, 5, t);
    tape_x_imm8(cc, 4);
    tape_x_rr(cc, 0x03 | w, reg, t);
    tape_x_mov_ri(cc, TAPE_R11, wide ? (int64_t)masks[2] : (int64_t)(uint32_t)masks[2], false);
    tape_x_rr(cc, 0x23 | w, reg, TAPE_R11);
    // x = x * 0x01.. >> 56 (24)
    tape_x_mov_ri(cc, TAPE_R11, wide ? (int64_t)masks[3] : (int64_t)(uint32_t)masks[3], false);
    tape_x_rr(cc, 0xaf | BUSTER_TAPE_X_0F | w, reg, TAPE_R11);
    tape_x_rr(cc, 0xc1 | w, 5, reg);
    tape_x_imm8(cc, wide ? 56 : 24);
    cc->gp_free |= 1u << t;
}

// Whether a pointer retyped from `from` to `to` (both pointers) points to a wider or more aligned type than `from`'s
// pointee: such a cast can hide the object's width or alignment from an atomic builtin reaching it (#4377). A void
// pointer's object is unknown, as clang's alignment warning doesn't know it, and a retyping that keeps the pointee's
// size and alignment (a qualifier's, a typedef's) hides nothing. A record's object isn't judged: the path doesn't carry
// the alignment of the container a member's address came from (the RAD Debugger's AlignType(16) lists, whose
// unions lnk.c compare-exchanges as `__int128`), so it keeps its earlier trust there (narrower than clang's warning).
static __attribute__((noinline)) bool tape_cc_widens_pointee(const TapeCC* cc, uint32_t from, uint32_t to)
{
    const uint32_t source = tape_cc_pointee(cc, from);
    const uint32_t target = tape_cc_pointee(cc, to);
    const uint32_t source_class = tape_cc_class(cc, source);
    return !tape_cc_void_pointer(cc, from) && source_class != TAPE_CLASS_RECORD &&
           (tape_cc_size(cc, target) > tape_cc_size(cc, source) || tape_cc_align(cc, target) > tape_cc_align(cc, source));
}

// Whether the value `v` is a builtin call's first argument, the object of an atomic one: clang judges the alignment of
// that operand alone, not of a compare-exchange's expected and desired pointers (the RAD Debugger's lnk.c casts
// `&old_head` to `__int128 *`, #4377).
static __attribute__((noinline)) bool tape_cc_builtin_object_argument(const TapeCC* cc, const TapeValue* v)
{
    const TapeOp* op = cc->otop;
    while (op > cc->ops && op->kind != TAPE_OP_CALL && op->kind != TAPE_OP_BASE)
    {
        op -= 1;
    }
    const TapeValue* const callee = cc->values + op->a;
    return op->kind == TAPE_OP_CALL && callee->kind == TAPE_VALUE_BUILTIN && v == callee + 1;
}

// An atomic builtin's `size`-byte object, its arguments made: the path leaves for the full pipeline's alignment
// warning and its libcall where an argument reached a member below its type's alignment (a packed or #pragma pack
// record's, counted since `callee` was named, tape_cc_member), as clang judges the operand expression. A pointer
// that only holds such an address is aligned to clang too. aligned(N) annotations are checked across the unit.
static __attribute__((noinline)) void tape_cc_atomic_operand(TapeCC* cc, const TapeValue* callee, uint32_t size)
{
    const uint32_t named = (uint32_t)callee->reg | (uint32_t)callee->index << 8;
    if (((cc->underaligned_members - named) & 0xffffu) != 0u)
    {
        tape_cc_bail(cc, "an atomic object's alignment after a layout annotation");
    }
    tape_cc_atomic_alignment(cc, 0, size);
}

// An atomic builtin's object: `p` a pointer to an integer (or, where `wide_ok`, a 16-byte integer or a pointer: a
// compare-exchange's, #4252), dereferenced to a memory operand; its callee is the value below its arguments. Its class,
// or TAPE_CLASS_VOID with the path left. A bitwise builtin (`bitwise`) on a pointer object leaves for clang's error,
// which its reason names (#4332).
static uint32_t tape_cc_atomic_object(TapeCC* cc, TapeValue* p, bool wide_ok, bool bitwise)
{
    uint32_t cls = TAPE_CLASS_VOID;
    if (tape_cc_decay(cc, p) != TAPE_CLASS_PTR)
    {
        tape_cc_bail(cc, "an atomic builtin whose first argument isn't a pointer");
    }
    else
    {
        tape_cc_deref(cc, p, false);
        tape_cc_ready(cc, p);
        const uint32_t object = tape_cc_class(cc, p->type);
        // (The builtins that come here change the object: a const one is clang's error, #3820.)
        if ((tape_cc_own_qualifiers(p->type) & BUSTER_TAPE_QUALIFIER_CONST) != 0)
        {
            tape_cc_bail(cc, "an atomic builtin that changes a const object");
        }
        // A pointer object's arithmetic and bitwise operations are clang's errors, and its values are checked by the
        // pointer's own conversions (#4377): only an integer object's builtins take the path.
        else if (tape_class_in(object, BUSTER_TAPE_CLASSES_INTEGER) && object != TAPE_CLASS_BOOL && ((BUSTER_TAPE_KINDS_MEMORY >> p->kind) & 1u) != 0)
        {
            cls = object;
        }
        else if (wide_ok && (tape_class_in(object, BUSTER_TAPE_CLASSES_WIDE128) || object == TAPE_CLASS_PTR) && ((BUSTER_TAPE_KINDS_MEMORY >> p->kind) & 1u) != 0)
        {
            cls = object;
        }
        else if (bitwise && object == TAPE_CLASS_PTR)
        {
            tape_cc_bail(cc, "an atomic builtin the path doesn't make, or a bitwise one on a pointer");
        }
        else
        {
            tape_cc_bail(cc, "an atomic builtin on an object the path doesn't make");
        }
        if (cls != TAPE_CLASS_VOID)
        {
            tape_cc_atomic_operand(cc, p - 1, tape_class_sizes[cls]);
        }
    }
    return cls;
}

// The operand-size bits of an instruction on a `cls` object: 66 for two bytes, REX.W for eight, the byte form's flag
// for one (whose opcode is one less).
static uint32_t tape_cc_atomic_size(uint32_t cls, uint32_t op)
{
    const uint32_t size = tape_class_sizes[cls];
    return size == 8u ? (op | BUSTER_TAPE_X_W) : (size == 2u ? (op | BUSTER_TAPE_X_66) : (size == 1u ? ((op - 1u) | BUSTER_TAPE_X_BYTE) : op));
}

// The memory orders' rules (tape_cc_atomic_orders), each the set of the six orders, as bits, clang takes for it without
// -Watomic-memory-ordering (Sema's isValidOrderingForOp): any for a read-modify-write and a compare-exchange's success;
// relaxed, consume, acquire and seq_cst for a load and a compare-exchange's failure; relaxed, release and seq_cst for a
// store and a clear. A compare-exchange's weak flag (0) is no order.
#define BUSTER_TAPE_ORDER_WEAK 0u
#define BUSTER_TAPE_ORDER_RMW 0x3fu
#define BUSTER_TAPE_ORDER_LOAD 0x27u
#define BUSTER_TAPE_ORDER_STORE 0x29u
#define BUSTER_TAPE_ORDER_FAILURE 0x27u

// An atomic builtin's memory orders, `count` of them from `orders`, the k-th of rule (rules >> 8k) & 0xff (#4252): each an
// integer (a constant one in int's range). A constant one outside its rule is clang's -Watomic-memory-ordering, which
// leaves but under -w; one known only
// when the code runs (c_builtin_atomic_rmw_helpers_test.c's, in main_unit_backend.c) is discarded and taken as seq_cst,
// the strongest (an order's code on x86 differs only for a store, whose seq_cst one is mov then mfence here, as is a
// clear's: clang's switch on it takes xchg there, mov for the others). False where one isn't an integer.
static bool tape_cc_atomic_orders(TapeCC* cc, TapeValue* orders, uint32_t count, uint32_t rules)
{
    bool ok = true;
    for (uint32_t k = 0; k < count && ok; k += 1)
    {
        TapeValue* const order = orders + k;
        const uint32_t rule = (rules >> (8u * k)) & 0xffu;
        const uint32_t cls = tape_cc_decay(cc, order);
        const int64_t value = order->kind == TAPE_VALUE_IMM ? tape_imm_normalize(cls, order->imm) : 0;
        // (A constant past int's range, which clang converts to int with a word of its own, isn't taken: #4295.)
        ok = tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && (order->kind != TAPE_VALUE_IMM || rule == BUSTER_TAPE_ORDER_WEAK || value == (int64_t)(int32_t)value);
        if (ok && order->kind == TAPE_VALUE_IMM)
        {
            if (rule != BUSTER_TAPE_ORDER_WEAK && (value < 0 || value > 5 || ((rule >> value) & 1u) == 0))
            {
                tape_cc_bail_warning(cc, "an atomic builtin's memory order clang warns of (-Watomic-memory-ordering)");
            }
        }
        else if (ok)
        {
            tape_cc_discard(cc, order);
            *order = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = rule == BUSTER_TAPE_ORDER_WEAK ? 0 : 5 };
        }
    }
    return ok;
}

// The atomic builtins of c_tape_atomic.c, and its read-modify-write loop, which the handlers below take too.
#include "buster/compiler/c_tape_atomic.c"
// The generic bit builtins (popcountg to the stdc ones) of c_tape_stdbit.c (#4252).
#include "buster/compiler/c_tape_stdbit.c"

// __builtin_prefetch's operands that are integer constant expressions (#4290), by the C rule. The name's scan finds them
// in its tokens, from the `(` to the matching `)`, where the name is read: an operand the path folds to a constant, `(int)
// (0.5 + 0.5)` or `(g(), 1)`, is no integer constant expression, and the value alone can't say which it was. The bits
// are the callee's flags, one for the address and one for the locality operands, with a bit that says the scan made them
// (a name read another way leaves the flags unset: no bits). An identifier leaves the scan too, though an enumerator is
// an integer constant expression: the path keeps no name's binding for it, so the unit leaves.
#define BUSTER_TAPE_PREFETCH_SCANNED 0x08u
#define BUSTER_TAPE_PREFETCH_ADDRESS_ICE 0x10u
#define BUSTER_TAPE_PREFETCH_OPERANDS_ICE 0x20u

// A token an integer constant expression can be made of, after `previous`: an integer literal, parentheses, operators on
// integers, the conditional and the type names of a cast. A `*` is a multiplication after an integer, or a pointer's
// declarator after a type name or another `*`; an `&` is a bitwise operator after an integer only. Elsewhere they may be
// a dereference or an address. A floating or other type name, a string, an identifier, a call's `(` or a comma isn't here.
static __attribute__((noinline, cold)) bool tape_cc_prefetch_token(uint32_t kind, uint32_t previous)
{
    bool ok = false;
    switch (kind)
    {
        case TAPE_INT:
        case TAPE_INT_PATTERN:
        case TAPE_CHAR:
        case TAPE_LPAREN:
        case TAPE_RPAREN:
        case TAPE_TILDE:
        case TAPE_BANG:
        case TAPE_QUESTION:
        case TAPE_COLON:
        case TAPE_SLASH:
        case TAPE_PERCENT:
        case TAPE_PLUS:
        case TAPE_MINUS:
        case TAPE_SHL:
        case TAPE_SHR:
        case TAPE_CARET:
        case TAPE_PIPE:
        case TAPE_LT:
        case TAPE_GT:
        case TAPE_LE:
        case TAPE_GE:
        case TAPE_EQ:
        case TAPE_NE:
        case TAPE_AMPAMP:
        case TAPE_PIPEPIPE:
        case TAPE_KW_VOID:
        case TAPE_KW_CHAR:
        case TAPE_KW_SHORT:
        case TAPE_KW_INT:
        case TAPE_KW_LONG:
        case TAPE_KW_SIGNED:
        case TAPE_KW_UNSIGNED:
        case TAPE_KW_BOOL:
            ok = true;
            break;
        case TAPE_STAR:
            ok = BUSTER_TAPE_KIND_INT(previous) || previous == TAPE_RPAREN || previous == TAPE_STAR || (previous >= TAPE_KW_VOID && previous <= TAPE_KW_BOOL);
            break;
        case TAPE_AMP:
            ok = BUSTER_TAPE_KIND_INT(previous) || previous == TAPE_RPAREN;
            break;
        default:
            break;
    }
    return ok;
}

// The scan of __builtin_prefetch's tokens from `open`, its name's `(`: the callee's bits lose one for each operand token
// the list above doesn't have. The window's end leaves the unit (no bits): the path reads no further than the window.
static __attribute__((noinline, cold)) void tape_cc_prefetch_scan(TapeCC* cc, TapeValue* callee, uint32_t open)
{
    const uint8_t* const kinds = cc->kinds;
    uint32_t bits = BUSTER_TAPE_PREFETCH_ADDRESS_ICE | BUSTER_TAPE_PREFETCH_OPERANDS_ICE;
    uint32_t group = BUSTER_TAPE_PREFETCH_ADDRESS_ICE;
    uint32_t depth = 0;
    uint32_t previous = TAPE_LPAREN;
    for (uint32_t at = open;; at += 1u)
    {
        const uint32_t kind = kinds[at];
        if (kind == TAPE_END || kind == TAPE_EOF)
        {
            bits = 0;
            break;
        }
        if (kind == TAPE_RPAREN && depth == 1u)
        {
            break;
        }
        if (kind == TAPE_COMMA && depth == 1u)
        {
            group = BUSTER_TAPE_PREFETCH_OPERANDS_ICE;
        }
        else if (!tape_cc_prefetch_token(kind, previous))
        {
            bits &= ~group;
        }
        depth += (uint32_t)(kind == TAPE_LPAREN) - (uint32_t)(kind == TAPE_RPAREN);
        previous = kind;
    }
    callee->flags = (uint8_t)((callee->flags & ~(BUSTER_TAPE_PREFETCH_ADDRESS_ICE | BUSTER_TAPE_PREFETCH_OPERANDS_ICE)) | BUSTER_TAPE_PREFETCH_SCANNED | bits);
}

// The token that closes the group `open` opens (`(`, `[` or `{`), or UINT32_MAX where the window ends first.
static __attribute__((noinline, cold)) uint32_t tape_cc_group_close(const uint8_t* kinds, uint32_t open)
{
    uint32_t depth = 0;
    uint32_t close = UINT32_MAX;
    for (uint32_t at = open; close == UINT32_MAX && kinds[at] != TAPE_END && kinds[at] != TAPE_EOF; at += 1u)
    {
        const uint32_t kind = kinds[at];
        depth += (uint32_t)(kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE) - (uint32_t)(kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE);
        close = depth == 0 ? at : UINT32_MAX;
    }
    return close;
}

// The integer constant expressions among an x86 builtin's arguments (#4252), found as tape_cc_prefetch_scan finds
// __builtin_prefetch's, from `open`, its name's `(`: a bit for each argument (from bit 0) whose tokens are all an
// integer constant expression's (tape_cc_prefetch_token's, an integer constant of any type, an enumerator's name, or
// `sizeof` or `_Alignof` with its operand in parentheses, whose tokens it skips: the operand isn't evaluated), and
// BUSTER_TAPE_ICE_SCANNED. A constant the path folds, `((*p)++, 3)`, is no integer constant expression, which clang
// wants for an immediate operand (tape_cc_builtin_row); a `sizeof` the path doesn't fold (a variable length array's)
// is no constant there either. The window's end gives no bit: the path reads no further than the window.
#define BUSTER_TAPE_ICE_SCANNED 0x80000000u
static __attribute__((noinline, cold)) uint32_t tape_cc_ice_scan(const TapeCC* cc, uint32_t open)
{
    const uint8_t* const kinds = cc->kinds;
    uint32_t ice = cc->kinds[open] == TAPE_LPAREN ? 0xffffffffu : 0u;
    uint32_t argument = 0;
    uint32_t depth = 0;
    uint32_t previous = TAPE_LPAREN;
    for (uint32_t at = open; ice != 0; at += 1u)
    {
        uint32_t kind = kinds[at];
        if ((kind == TAPE_KW_SIZEOF || kind == TAPE_KW_ALIGNOF) && kinds[at + 1u] == TAPE_LPAREN)
        {
            // The operand's group stands as one constant: a `*` or `&` after it is the binary operator's. A group the
            // window ends in is read on token by token to the window's end, which gives no bit.
            const uint32_t close = tape_cc_group_close(kinds, at + 1u);
            kind = close != UINT32_MAX ? TAPE_INT : kind;
            at = close != UINT32_MAX ? close : at;
        }
        else if (kind == TAPE_NUMBER && cc->tape->numbers[cc->data[at]].type <= TAPE_NUMBER_ULLONG)
        {
            kind = TAPE_INT;
        }
        else if (previous == TAPE_LPAREN && kind == TAPE_KW_ENUM && kinds[at + 1u] == TAPE_IDENT && kinds[at + 2u] == TAPE_RPAREN)
        {
            // A cast to an enumerated type by its tag (#4252), an integer type's: `(enum turn)`. The tag is read as the
            // type's keyword is.
            kind = TAPE_KW_INT;
            at += 1u;
        }
        else if (previous == TAPE_LPAREN && kind == TAPE_IDENT && kinds[at + 1u] == TAPE_RPAREN && cc->bindings[cc->data[at]].kind == TAPE_VALUE_TYPEDEF &&
                 tape_class_in(tape_cc_class(cc, cc->bindings[cc->data[at]].type), BUSTER_TAPE_CLASSES_INTEGER))
        {
            // A cast to a typedef of an integer or an enumerated type (#4252), as to its keywords' type: a typedef of a
            // pointer's isn't (clang's error).
            kind = TAPE_KW_INT;
        }
        if (kind == TAPE_END || kind == TAPE_EOF)
        {
            ice = 0;
        }
        else if (kind == TAPE_RPAREN && depth == 1u)
        {
            break;
        }
        else if (kind == TAPE_COMMA && depth == 1u)
        {
            argument += 1u;
        }
        else if (!tape_cc_prefetch_token(kind, previous) && !(kind == TAPE_IDENT && cc->bindings[cc->data[at]].kind == TAPE_VALUE_IMM))
        {
            ice &= ~(argument < 31u ? 1u << argument : 0u);
        }
        // (Brackets and braces too: a comma inside `b[i, 0]` or `(v4){1, 2, 3, 4}` separates no argument.)
        depth += (uint32_t)(kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE) - (uint32_t)(kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE);
        previous = kind;
    }
    return ice;
}

// Whether __builtin_cpu_supports's argument is spelled as clang wants it (#4252): from `open`, its name's `(`, string
// literals without a prefix in as many parentheses as close after them, and the call's `)`. clang tests the spelling,
// not the value: `*&"popcnt"`, `(&"popcnt")[0]` and a statement expression's literal are its error, but they are the
// literal's array to the path; a prefix's literal is another type's (L"popcnt" clang's error, C23's u8"popcnt" its
// -Wpointer-sign, which the path's u8 literal, plain chars, can't say). Clang's other spellings (`__extension__`,
// `_Generic`'s, `__builtin_choose_expr`'s, C17's u8"popcnt") and the window's end give 0, as a call the scan didn't see
// open does: the unit leaves. (No literal in the parentheses is no argument, or clang's error of an empty `()`, both
// refused besides.)
static __attribute__((noinline, cold)) uint32_t tape_cc_literal_scan(const TapeCC* cc, uint32_t open)
{
    const uint8_t* const kinds = cc->kinds;
    uint32_t at = open + 1u;
    uint32_t depth = 0;
    while (kinds[at] == TAPE_LPAREN)
    {
        depth += 1u;
        at += 1u;
    }
    bool plain = true;
    while (kinds[at] == TAPE_STRING && plain)
    {
        const TapeString* const string = cc->tape->strings + cc->data[at];
        plain = (string->prefix | (string->flags & BUSTER_TAPE_STRING_U8)) == 0;
        at += (uint32_t)plain;
    }
    bool closed = true;
    for (uint32_t i = 0; i <= depth && closed; i += 1)
    {
        closed = kinds[at + i] == TAPE_RPAREN;
    }
    return (uint32_t)closed;
}

// The scans of a builtin's call that the operand loop's one cold test takes as the call opens, all but
// __builtin_bit_cast's (#4252), from `open`, its name's `(`: what the builtin's checks need of tokens the call's
// operands don't keep. One call from the loop: the three calls there kept a register of the loop's on the stack for
// each call it read (sqlite3.c's plain -c 54.2K instructions:u and 0.1% of its cycles on the 9700X).
static uint32_t tape_cc_dump_scan(const TapeCC* cc, uint32_t open);

static __attribute__((noinline, cold)) void tape_cc_builtin_open_scan(TapeCC* cc, uint32_t open)
{
    TapeValue* const callee = cc->vtop;
    if (callee->imm == TAPE_BUILTIN_PREFETCH)
    {
        tape_cc_prefetch_scan(cc, callee, open);
    }
    else if (callee->imm == TAPE_BUILTIN_LATE + CBUILTIN_DUMP_STRUCT)
    {
        // (Whether its printer and other arguments are evaluated once: c_tape_dump.c.)
        callee->sym = tape_cc_dump_scan(cc, open);
    }
    else if (callee->imm == TAPE_BUILTIN_LATE + CBUILTIN_CPU_SUPPORTS)
    {
        // (Its argument's spelling: tape_cc_builtin_cpu_supports.)
        callee->sym = tape_cc_literal_scan(cc, open);
    }
    else
    {
        // (A row's integer constant expressions, for its immediate operands: tape_cc_builtin_row; __builtin_frame_address's
        // and __builtin_return_address's level, tape_cc_builtin_machine; fpclassify's selectors and isfpclass's mask,
        // tape_cc_builtin_classify; and __builtin_alloca_with_align's alignment, tape_cc_builtin_alloca.)
        callee->sym = tape_cc_ice_scan(cc, open);
    }
}

static uint32_t tape_cc_type_name(TapeCC* cc);

// __builtin_bit_cast's call opens (#4252), `callee` its name's value and `name` the name's token: the type and its
// comma are read here, the type kept in the callee's value, and the call's frame waits for the one operand.
static __attribute__((noinline, cold)) void tape_cc_bit_cast_open(TapeCC* cc, TapeValue* callee, uint32_t name)
{
#if BUSTER_TAPE_DWARF
    const TapeOp frame = { .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(callee - cc->values), .b = cc->lines[name], .c = cc->line_files[name] };
#else
    const TapeOp frame = { .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(callee - cc->values) };
    (void)name;
#endif
    cc->pos = name + 2u;
    callee->sym = tape_cc_type_name(cc);
    tape_cc_expect(cc, TAPE_COMMA, "expected , after __builtin_bit_cast's type");
    tape_cc_push_op(cc, frame);
}

// __builtin_bit_cast(T, x) (#4252; clang's own headers' _castf32_u32 and its kin): x's bytes as a T of x's size. The
// value is written to a temporary and read there as a T: scalars that a register holds (integers, pointers, float and
// double) and records, vectors among them. A constant's cast clang folds, and says of its value what it says of any
// constant: the unit leaves, as for the types the path doesn't store whole (long double, 128-bit integers).
static __attribute__((noinline, cold)) TapeValue tape_cc_bit_cast(TapeCC* cc, const TapeValue* callee, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    const uint32_t to = tape_cc_unqualified(callee->sym);
    const uint32_t taken = BUSTER_TAPE_CLASSES_GP | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_RECORD);
    const uint32_t from_before = argc == 1u ? tape_cc_class(cc, args->type) : (uint32_t)TAPE_CLASS_VOID;
    if (argc != 1u || from_before == TAPE_CLASS_ARRAY || from_before == TAPE_CLASS_FUNCTION)
    {
        tape_cc_bail(cc, "a __builtin_bit_cast the path doesn't make (its operands' count, an array's or a function's)");
    }
    else
    {
        const uint32_t from = tape_cc_decay(cc, args);
        const uint32_t to_class = tape_cc_class(cc, to);
        const uint32_t size = tape_class_in(from, taken) ? tape_cc_size(cc, args->type) : 0u;
        if (!tape_class_in(from, taken) || !tape_class_in(to_class, taken) || size == 0 || size != tape_cc_size(cc, to))
        {
            tape_cc_bail(cc, "a __builtin_bit_cast of types the path doesn't store whole, or of different sizes");
        }
        else if (args->kind == TAPE_VALUE_IMM)
        {
            tape_cc_bail(cc, "a __builtin_bit_cast of a constant, which clang folds");
        }
        else
        {
            const int32_t slot = tape_cc_temp_slot(cc, size, 16);
            TapeValue place = { .type = tape_cc_unqualified(args->type), .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
            tape_cc_store_classes(cc, &place, args, from, from);
            args->kind = TAPE_VALUE_VOID;
            result = (TapeValue){ .type = to, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot, .flags = (uint8_t)(to_class == TAPE_CLASS_RECORD ? BUSTER_TAPE_VALUE_TEMPORARY : 0u) };
        }
    }
    return result;
}

// An atomic store's value, `args[1]`, for a pointer object, `args[0]`: whether it is a null pointer constant as its
// literal wrote it (`0`, `0L`), which takes the object's type. A zero an operation, a cast or a character made is
// clang's -Wnon-literal-null-conversion (the call's marks, tape_cc_call), and any other integer its error.
static __attribute__((noinline, cold)) bool tape_cc_atomic_null(TapeCC* cc, TapeValue* args)
{
    const bool null = args[1].kind == TAPE_VALUE_IMM && args[1].imm == 0 && tape_class_in(tape_cc_class(cc, args[1].type), BUSTER_TAPE_CLASSES_INTEGER) &&
                      ((cc->builtin_made_zeros >> BUSTER_TAPE_ARGUMENT_BIT(1u)) & 1u) == 0;
    if (null)
    {
        args[1].type = tape_cc_unqualified(args->type);
    }
    return null;
}

// __builtin_prefetch (#4123, #4290): an address (a pointer, or a null pointer constant) and up to two locality operands
// that are integer constants in range. An operand the path folds to a constant must be an integer constant expression
// by the scan (tape_cc_prefetch_scan), the address's included. A volatile object's address warns
// (-Wincompatible-pointer-types-discards-qualifiers, as `const void *` discards it), so under -w the unit stays.
static __attribute__((noinline, cold)) void tape_cc_prefetch(TapeCC* cc, const TapeValue* callee, TapeValue* args, uint32_t argc)
{
    const uint32_t bits = (callee->flags & BUSTER_TAPE_PREFETCH_SCANNED) != 0 ? callee->flags : 0u;
    const uint32_t cls = argc == 0 ? TAPE_CLASS_VOID : tape_cc_decay(cc, args);
    const bool null = tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && args[0].kind == TAPE_VALUE_IMM && args[0].imm == 0;
    if (argc < 1u || argc > 3u || (cls != TAPE_CLASS_PTR && !null))
    {
        tape_cc_bail(cc, "__builtin_prefetch without an address or with the wrong number of arguments");
    }
    else
    {
        if (args[0].kind == TAPE_VALUE_IMM && (bits & BUSTER_TAPE_PREFETCH_ADDRESS_ICE) == 0)
        {
            tape_cc_bail(cc, "__builtin_prefetch's address that is a constant but not an integer constant expression");
        }
        for (uint32_t i = 1u; i < argc; i += 1u)
        {
            if (args[i].kind != TAPE_VALUE_IMM || !tape_class_in(tape_cc_class(cc, args[i].type), BUSTER_TAPE_CLASSES_INTEGER) ||
                (uint64_t)args[i].imm > (i == 1u ? 1u : 3u))
            {
                tape_cc_bail(cc, "__builtin_prefetch's arguments that aren't integer constants in range");
            }
            else if ((bits & BUSTER_TAPE_PREFETCH_OPERANDS_ICE) == 0)
            {
                tape_cc_bail(cc, "__builtin_prefetch's arguments that aren't integer constant expressions");
            }
        }
        if (cls == TAPE_CLASS_PTR && !null && (tape_cc_array_qualifiers(cc, tape_cc_pointee(cc, args[0].type)) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
        {
            tape_cc_bail_warning(cc, "__builtin_prefetch's address to a volatile object (-Wincompatible-pointer-types-discards-qualifiers)");
        }
    }
}

// The builtins of RAD Debugger's base layer and others (#3743): bit counts, rotates, hints, and the read-modify-write
// atomics. Each consumes `args` and gives its result.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_more(TapeCC* cc, uint32_t builtin, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    switch (builtin)
    {
        case TAPE_BUILTIN_ISNAN:
        {
            // glibc's isnan(x), whatever x's floating type: x compared with itself, once computed, is unordered where
            // it is a NaN, which the comparison's parity flag says.
            const uint32_t cls = argc == 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
            result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_FLAGS, .reg = TAPE_CC_P };
            if (cls == TAPE_CLASS_F32 || cls == TAPE_CLASS_F64)
            {
                tape_cc_to_xmm(cc, args, cls);
                tape_x_rr(cc, 0x2e | BUSTER_TAPE_X_0F | (cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_66 : 0u), args->reg, args->reg);
                tape_cc_release(cc, args);
            }
            else if (cls == TAPE_CLASS_F80 && (cc->bindings[BUSTER_TAPE_FP_SLOT].imm & (BUSTER_TAPE_FP_ENV | BUSTER_TAPE_FP_STRICT)) != 0)
            {
                // strictfp code's isnan is LLVM's integer test, a pseudo-denormal among the NaNs (#4252).
                result = tape_cc_x87_classify(cc, CBUILTIN_ISNAN, args, 0, NULL);
            }
            else if (cls == TAPE_CLASS_F80)
            {
                // fucomip st(0), st(0): the value on the x87 stack against itself, and popped.
                tape_cc_f80_push(cc, args, cls);
                tape_x_x87(cc, 0xdf, 0xe8);
            }
            else
            {
                tape_cc_bail(cc, "__builtin_isnan of a value that isn't floating");
            }
            args[0].kind = TAPE_VALUE_VOID;
            break;
        }
        case TAPE_BUILTIN_POPCOUNT:
        case TAPE_BUILTIN_POPCOUNTLL:
        {
            const bool wide = builtin == TAPE_BUILTIN_POPCOUNTLL;
            const uint32_t cls = argc == 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
            if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
            {
                tape_cc_bail(cc, "a bit builtin of a value that isn't an integer");
            }
            else if (args->kind == TAPE_VALUE_IMM && !cc->request->quiet && (args->imm < 0 || (!wide && (uint64_t)args->imm > UINT32_MAX)))
            {
                tape_cc_bail_warning(cc, "a bit builtin's constant argument outside its unsigned parameter (-Wconstant-conversion)");
            }
            else if (args->kind == TAPE_VALUE_IMM)
            {
                // A constant's count is a constant, as clang folds it (#4252: main_unit_types.c's _Static_asserts).
                const uint64_t value = (uint64_t)args->imm & (wide ? UINT64_MAX : UINT64_C(0xffffffff));
                result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = (int64_t)__builtin_popcountll(value) };
                args[0].kind = TAPE_VALUE_VOID;
            }
            else
            {
                tape_cc_arith_reg(cc, args, cls, wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
                if (cc->function_popcnt)
                {
                    tape_x_rr(cc, 0xb8 | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F | (wide ? BUSTER_TAPE_X_W : 0u), args->reg, args->reg);
                }
                else
                {
                    tape_cc_popcount(cc, args->reg, wide);
                }
                result = args[0];
                result.type = BUSTER_TAPE_T_INT;
                result.flags = 0;
                args[0].kind = TAPE_VALUE_VOID;
            }
            break;
        }
        case TAPE_BUILTIN_ROTL32:
        case TAPE_BUILTIN_ROTL64:
        case TAPE_BUILTIN_ROTR32:
        case TAPE_BUILTIN_ROTR64:
        {
            const bool wide = builtin == TAPE_BUILTIN_ROTL64 || builtin == TAPE_BUILTIN_ROTR64;
            const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
            const uint32_t extension = builtin == TAPE_BUILTIN_ROTL32 || builtin == TAPE_BUILTIN_ROTL64 ? 0u : 1u;
            const uint32_t cls = argc == 2u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
            const uint32_t count_class = argc == 2u ? tape_cc_decay(cc, args + 1) : TAPE_CLASS_VOID;
            const uint32_t to = wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32;
            if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) || !tape_class_in(count_class, BUSTER_TAPE_CLASSES_INTEGER))
            {
                tape_cc_bail(cc, "a rotate of a value that isn't an integer");
            }
            else if (args[1].kind == TAPE_VALUE_IMM)
            {
                tape_cc_arith_reg(cc, args, cls, to);
                tape_x_rr(cc, 0xc1 | w, extension, args->reg);
                tape_x_imm8(cc, (int32_t)((uint64_t)args[1].imm & (wide ? 63u : 31u)));
            }
            else
            {
                // The count into rcx, then the value, which can't be in rcx any more (as a shift's).
                TapeValue* const b = args + 1;
                if (!(b->kind == TAPE_VALUE_REG && b->reg == TAPE_RCX))
                {
                    tape_cc_gp_evict(cc, TAPE_RCX);
                    tape_cc_ready(cc, b);
                    TapeValue count = *b;
                    tape_cc_gp_take(cc, TAPE_RCX);
                    tape_cc_load_into(cc, &count, count_class, count_class, TAPE_RCX);
                    tape_cc_gp_take(cc, TAPE_RCX);
                    b->kind = TAPE_VALUE_REG;
                    b->reg = TAPE_RCX;
                    b->index = 0;
                    b->flags = 0;
                }
                tape_cc_arith_reg(cc, args, cls, to);
                tape_x_rr(cc, 0xd3 | w, extension, args->reg);
                cc->gp_free |= 1u << TAPE_RCX;
                b->kind = TAPE_VALUE_VOID;
            }
            if (cc->bail == NULL)
            {
                result = args[0];
                result.type = wide ? BUSTER_TAPE_T_ULLONG : BUSTER_TAPE_T_UINT;
                result.flags = 0;
                args[0].kind = TAPE_VALUE_VOID;
            }
            break;
        }
        case TAPE_BUILTIN_ATOMIC_ADD_FETCH:
        case TAPE_BUILTIN_ATOMIC_SUB_FETCH:
        case TAPE_BUILTIN_ATOMIC_FETCH_ADD:
        case TAPE_BUILTIN_ATOMIC_FETCH_SUB:
        case TAPE_BUILTIN_ATOMIC_EXCHANGE:
        {
            // lock xadd (or xchg, locked by itself) of the value's register with the object: the old value is
            // then in the register; the operation's result is the old one combined with a copy of the value.
            // (A float's or a double's exchange is c_tape_atomic_float.c's, #4252.)
            const uint32_t pointee_class = argc == 3u && tape_cc_decay(cc, args) == TAPE_CLASS_PTR ? tape_cc_class(cc, tape_cc_pointee(cc, args->type)) : TAPE_CLASS_VOID;
            if (__builtin_expect(builtin == TAPE_BUILTIN_ATOMIC_EXCHANGE && (pointee_class == TAPE_CLASS_F32 || pointee_class == TAPE_CLASS_F64), 0))
            {
                result = tape_cc_atomic_float(cc, TAPE_ATOMIC_FLOAT_EXCHANGE, args, argc);
                break;
            }
            const uint32_t cls = argc == 3u && tape_cc_atomic_orders(cc, args + 2, 1u, BUSTER_TAPE_ORDER_RMW) ? tape_cc_atomic_object(cc, args, false, false) : TAPE_CLASS_VOID;
            const uint32_t value_class = cls != TAPE_CLASS_VOID ? tape_cc_decay(cc, args + 1) : TAPE_CLASS_VOID;
            if (cls == TAPE_CLASS_VOID || !tape_class_in(value_class, BUSTER_TAPE_CLASSES_INTEGER))
            {
                tape_cc_bail(cc, "an atomic builtin the path doesn't make");
            }
            else
            {
                const bool exchange = builtin == TAPE_BUILTIN_ATOMIC_EXCHANGE;
                const bool subtract = builtin == TAPE_BUILTIN_ATOMIC_SUB_FETCH || builtin == TAPE_BUILTIN_ATOMIC_FETCH_SUB;
                const bool new_value = builtin == TAPE_BUILTIN_ATOMIC_ADD_FETCH || builtin == TAPE_BUILTIN_ATOMIC_SUB_FETCH;
                const uint32_t w = tape_class_sizes[cls] == 8u ? BUSTER_TAPE_X_W : 0u;
                tape_cc_arith_reg(cc, args + 1, value_class, tape_class_sizes[cls] == 8u ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
                const uint32_t value = args[1].reg;
                if (subtract)
                {
                    tape_x_rr(cc, 0xf7 | w, 3, value);
                }
                uint32_t copy = 0;
                if (new_value)
                {
                    copy = tape_cc_gp_alloc(cc);
                    tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, copy, value);
                }
                if (!exchange)
                {
                    tape_x_byte(cc, 0xf0);
                }
                tape_x_rm(cc, tape_cc_atomic_size(cls, exchange ? 0x87u : (0xc1u | BUSTER_TAPE_X_0F)), value, args, 0);
                if (new_value)
                {
                    tape_x_rr(cc, 0x03 | w, value, copy);
                    cc->gp_free |= 1u << copy;
                }
                tape_cc_release(cc, args);
                args[0].kind = TAPE_VALUE_VOID;
                result = args[1];
                result.type = tape_cc_unqualified(args[0].type);
                result.flags = 0;
                if (tape_class_sizes[cls] < 4u)
                {
                    // The narrow result's upper bits: the class's own extension.
                    TapeValue narrow = result;
                    tape_cc_convert(cc, &narrow, TAPE_CLASS_U32, result.type);
                    result = narrow;
                }
                args[1].kind = TAPE_VALUE_VOID;
            }
            break;
        }
        case TAPE_BUILTIN_ATOMIC_FETCH_OR:
        case TAPE_BUILTIN_ATOMIC_FETCH_AND:
        case TAPE_BUILTIN_ATOMIC_FETCH_XOR:
        case TAPE_BUILTIN_ATOMIC_OR_FETCH:
        case TAPE_BUILTIN_ATOMIC_AND_FETCH:
        case TAPE_BUILTIN_ATOMIC_XOR_FETCH:
        case TAPE_BUILTIN_ATOMIC_FETCH_MIN:
        case TAPE_BUILTIN_ATOMIC_FETCH_MAX:
        case TAPE_BUILTIN_ATOMIC_MIN_FETCH:
        case TAPE_BUILTIN_ATOMIC_MAX_FETCH:
        {
            // A lock cmpxchg loop: the old value in rax, the new one made from it in r11 and exchanged where the
            // object still holds the old (rax takes what it holds where it doesn't). The result is the old or the new.
            const uint32_t cls = argc == 3u && tape_cc_atomic_orders(cc, args + 2, 1u, BUSTER_TAPE_ORDER_RMW) ? tape_cc_atomic_object(cc, args, false, true) : TAPE_CLASS_VOID;
            const uint32_t value_class = cls != TAPE_CLASS_VOID ? tape_cc_decay(cc, args + 1) : TAPE_CLASS_VOID;
            const uint32_t which = builtin - TAPE_BUILTIN_ATOMIC_FETCH_OR;
            // (clang's min and max, #4252, compare in the object's width and signedness: a narrower object's register
            // isn't extended here, so it leaves.)
            const bool extreme = which >= 6u;
            // (A bitwise operation on a pointer object is clang's error, #4332: the object is an integer.)
            if (cls == TAPE_CLASS_VOID || !tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) || !tape_class_in(value_class, BUSTER_TAPE_CLASSES_INTEGER))
            {
                tape_cc_bail(cc, "an atomic builtin the path doesn't make, or a bitwise one on a pointer");
                break;
            }
            if (extreme && tape_class_sizes[cls] < 4u)
            {
                // A narrower object's min or max compares the extended values: c_tape_atomic.c's loop (#4252).
                result = tape_cc_atomic_loop(cc, which == 6u || which == 8u ? TAPE_ATOMIC_MIN : TAPE_ATOMIC_MAX, cls, args, args + 1, which >= 8u);
                break;
            }
            static const uint8_t alus[6] = { 0x0b, 0x23, 0x33, 0x0b, 0x23, 0x33 }; // or, and, xor r, r/m
            // cmov's condition after cmp old, value: the value where it is the smaller (min) or the larger (max).
            const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
            const bool max = which == 7u || which == 9u;
            const uint32_t condition = max ? (is_signed ? 0x4cu : 0x42u) : (is_signed ? 0x4fu : 0x47u); // cmovl, cmovb; cmovg, cmova
            const bool new_value = (which >= 3u && which < 6u) || which >= 8u;
            const uint32_t w = tape_class_sizes[cls] == 8u ? BUSTER_TAPE_X_W : 0u;
            tape_cc_gp_evict(cc, TAPE_RAX);
            tape_cc_gp_take(cc, TAPE_RAX);
            tape_cc_arith_reg(cc, args + 1, value_class, tape_class_sizes[cls] == 8u ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
            const uint32_t value = args[1].reg;
            tape_cc_ready(cc, args);
            tape_x_rm(cc, tape_cc_atomic_size(cls, 0x8bu), TAPE_RAX, args, 0);
            const uint32_t top = tape_cc_here(cc);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RAX);
            if (extreme)
            {
                tape_x_rr(cc, 0x3b | w, TAPE_R11, value);
                tape_x_rr(cc, condition | BUSTER_TAPE_X_0F | w, TAPE_R11, value);
            }
            else
            {
                tape_x_rr(cc, alus[which] | w, TAPE_R11, value);
            }
            tape_x_byte(cc, 0xf0);
            tape_x_rm(cc, tape_cc_atomic_size(cls, 0xb1u | BUSTER_TAPE_X_0F), TAPE_R11, args, 0);
            tape_cc_patch_chain(cc, tape_cc_jump_if(cc, TAPE_CC_NE, 0), top);
            // The result in the value's register, at the object's width.
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, value, new_value ? TAPE_R11 : TAPE_RAX);
            cc->gp_free |= 1u << TAPE_RAX;
            tape_cc_release(cc, args);
            args[0].kind = TAPE_VALUE_VOID;
            result = args[1];
            result.type = tape_cc_unqualified(args[0].type);
            result.flags = 0;
            if (tape_class_sizes[cls] < 4u)
            {
                TapeValue narrow = result;
                tape_cc_convert(cc, &narrow, TAPE_CLASS_U32, result.type);
                result = narrow;
            }
            args[1].kind = TAPE_VALUE_VOID;
            break;
        }
        case TAPE_BUILTIN_ATOMIC_COMPARE_EXCHANGE:
        {
            // lock cmpxchg (cmpxchg16b for 16 bytes) against the expected value in rax (rdx:rax), which is written
            // back to its object only where the exchange failed (#4294: a successful one leaves the object as the
            // desired value, even when the expected object is the same object); the result is ZF.
            const uint32_t orders = BUSTER_TAPE_ORDER_WEAK | (BUSTER_TAPE_ORDER_RMW << 8) | (BUSTER_TAPE_ORDER_FAILURE << 16);
            const uint32_t cls = argc == 6u && tape_cc_atomic_orders(cc, args + 3, 3u, orders) ? tape_cc_atomic_object(cc, args, true, false) : TAPE_CLASS_VOID;
            const bool wide = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128);
            if (cls == TAPE_CLASS_VOID || tape_cc_decay(cc, args + 1) != TAPE_CLASS_PTR)
            {
                tape_cc_bail(cc, "an atomic compare-exchange the path doesn't make");
                break;
            }
            tape_cc_gp_evict(cc, TAPE_RAX);
            tape_cc_gp_take(cc, TAPE_RAX);
            if (wide)
            {
                tape_cc_gp_evict(cc, TAPE_RDX);
                tape_cc_gp_take(cc, TAPE_RDX);
                tape_cc_gp_evict(cc, TAPE_RCX);
                tape_cc_gp_take(cc, TAPE_RCX);
            }
            tape_cc_deref(cc, args + 1, false);
            tape_cc_ready(cc, args + 1);
            TapeValue* const expected = args + 1;
            TapeValue* const desired = args + 2;
            const uint32_t desired_class = tape_cc_decay(cc, desired);
            if (tape_cc_class(cc, expected->type) != cls || ((BUSTER_TAPE_KINDS_MEMORY >> expected->kind) & 1u) == 0)
            {
                tape_cc_bail(cc, "an atomic compare-exchange whose expected value isn't the object's type");
            }
            else if (tape_cc_own_qualifiers(expected->type) != 0)
            {
                // A const or volatile expected object discards its qualifiers: clang's warning (#4214). Left under -w
                // too: the path doesn't write back to a qualified object here.
                tape_cc_bail(cc, "an atomic compare-exchange whose expected object is qualified");
            }
            else if (wide)
            {
                tape_cc_ready(cc, desired);
                if (!tape_class_in(desired_class, BUSTER_TAPE_CLASSES_WIDE128) || ((BUSTER_TAPE_KINDS_MEMORY >> desired->kind) & 1u) == 0)
                {
                    tape_cc_bail(cc, "a 16-byte compare-exchange whose new value isn't an object");
                }
                else
                {
                    TapeValue expected_high = *expected;
                    expected_high.disp += 8;
                    TapeValue desired_high = *desired;
                    desired_high.disp += 8;
                    // rbx is the instruction's and no temporary's: kept in r11 around it.
                    tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBX);
                    tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, expected, 0);
                    tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RDX, &expected_high, 0);
                    tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RBX, desired, 0);
                    tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RCX, &desired_high, 0);
                    tape_x_byte(cc, 0xf0);
                    tape_x_rm(cc, 0xc7 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, 1, args, 0);
                    // Only a failed exchange writes the expected value back; mov leaves ZF for the result.
                    const uint32_t exchanged = tape_cc_jump_if(cc, TAPE_CC_E, 0);
                    tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RAX, expected, 0);
                    tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RDX, &expected_high, 0);
                    tape_cc_patch_chain(cc, exchanged, tape_cc_here(cc));
                    tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RBX, TAPE_R11);
                    // sete cl; movzx ecx, cl
                    tape_x_rr(cc, 0x94 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, TAPE_RCX);
                    tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, TAPE_RCX, TAPE_RCX);
                    cc->gp_free |= (1u << TAPE_RAX) | (1u << TAPE_RDX);
                    result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = TAPE_RCX };
                    tape_cc_release(cc, desired);
                    desired->kind = TAPE_VALUE_VOID;
                }
            }
            else if (cls == TAPE_CLASS_PTR && (desired_class != TAPE_CLASS_PTR || tape_cc_unqualified(desired->type) != tape_cc_unqualified(args->type) ||
                                               tape_cc_unqualified(expected->type) != tape_cc_unqualified(args->type)))
            {
                // A pointer object's (#4252, c_check_wide.c's region): its expected object and its new value of its very
                // type, as the full pipeline's conversions judge any other (a null constant's, another pointer's).
                tape_cc_bail(cc, "an atomic compare-exchange of a pointer object whose expected or new value isn't of its type");
            }
            else if (cls != TAPE_CLASS_PTR && !tape_class_in(desired_class, BUSTER_TAPE_CLASSES_INTEGER))
            {
                tape_cc_bail(cc, "an atomic compare-exchange whose new value isn't an integer");
            }
            else
            {
                tape_cc_arith_reg(cc, desired, desired_class, tape_class_sizes[cls] == 8u ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
                const uint32_t value = desired->reg;
                tape_x_rm(cc, tape_cc_atomic_size(cls, 0x8bu), TAPE_RAX, expected, 0);
                tape_x_byte(cc, 0xf0);
                tape_x_rm(cc, tape_cc_atomic_size(cls, 0xb1u | BUSTER_TAPE_X_0F), value, args, 0);
                // Only a failed exchange writes the expected value back (#4294); mov leaves ZF for the result.
                const uint32_t exchanged = tape_cc_jump_if(cc, TAPE_CC_E, 0);
                tape_x_rm(cc, tape_cc_atomic_size(cls, 0x89u), TAPE_RAX, expected, 0);
                tape_cc_patch_chain(cc, exchanged, tape_cc_here(cc));
                // sete; movzx: the result in the new value's register.
                tape_x_rr(cc, 0x94 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, value);
                tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, value, value);
                cc->gp_free |= 1u << TAPE_RAX;
                result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = (uint8_t)value };
                desired->kind = TAPE_VALUE_VOID;
            }
            tape_cc_release(cc, args);
            args[0].kind = TAPE_VALUE_VOID;
            tape_cc_release(cc, expected);
            expected->kind = TAPE_VALUE_VOID;
            break;
        }
        default:
            tape_cc_bail(cc, "a builtin the path doesn't make");
            break;
    }
    return result;
}

// Whether __builtin_constant_p's argument, in the program's floating-point environment (#4248), is compiled into kept
// code (TapeCC.fp_query, tape_cc_constant_p): its tokens up to its `)`, in the window, are constants, names of local
// objects or enumerators whose arithmetic type is neither const nor volatile, operators but assignments, ++ and --,
// casts to arithmetic types, __builtin_constant_p itself, and parentheses that aren't a call's. An effect (clang doesn't
// evaluate the argument), a global object (its symbol, which clang's code refers to), any other token or a window that
// ends first leave the argument to code that isn't kept.
static __attribute__((noinline, cold)) bool tape_cc_constant_p_live(TapeCC* cc)
{
    uint32_t depth = 1;
    uint32_t i = cc->pos + 1u;
    uint32_t previous = TAPE_LPAREN;
    bool pure = true;
    while (pure && depth != 0)
    {
        const uint32_t kind = cc->kinds[i];
        if (kind == TAPE_LPAREN)
        {
            pure = previous != TAPE_IDENT && previous != TAPE_RPAREN && previous != TAPE_RBRACKET;
            depth += 1;
        }
        else if (kind == TAPE_RPAREN)
        {
            depth -= 1;
        }
        else if (kind == TAPE_IDENT)
        {
            const TapeValue binding = cc->bindings[cc->data[i]];
            const bool object = binding.kind == TAPE_VALUE_IMM || binding.kind == TAPE_VALUE_LOCAL || binding.kind == TAPE_VALUE_REG || binding.kind == TAPE_VALUE_XMM;
            pure = object && tape_class_in(tape_cc_class(cc, binding.type), BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80)) &&
                   (tape_cc_own_qualifiers(binding.type) & (BUSTER_TAPE_QUALIFIER_CONST | BUSTER_TAPE_QUALIFIER_VOLATILE)) == 0;
        }
        else
        {
            pure = BUSTER_TAPE_KIND_INT(kind) || kind == TAPE_NUMBER || kind == TAPE_TILDE || kind == TAPE_BANG || (kind >= TAPE_STAR && kind <= TAPE_PIPEPIPE) ||
                   kind == TAPE_QUESTION || kind == TAPE_COLON || kind == TAPE_COMMA || kind == TAPE_KW_CONSTANT_P || (kind >= TAPE_KW_CHAR && kind <= TAPE_KW_BOOL);
        }
        // (A cast's `)` follows its type's keyword: an operand's parenthesis may follow it, as an operator's.)
        previous = kind == TAPE_RPAREN && previous >= TAPE_KW_CHAR && previous <= TAPE_KW_BOOL ? TAPE_QUESTION : kind;
        i += 1u;
    }
    return pure;
}

// Whether every operand of __builtin_constant_p's argument is evaluated and one of them reads a parameter or a local
// variable that isn't const, which clang's evaluator can't read (tape_cc_constant_p, #4252): its tokens up to its `)`,
// in the window, are names of such scalars, constants, `*`, subscripts, casts to an arithmetic type's keywords or to a
// typedef's name, parentheses that aren't a call's, and the operators that evaluate both operands but `&` (clang knows
// a local's address: `&x - &x` folds). A const local (clang reads its initializer: `*q` of `int* const q = &g` folds
// where g is const), an object of static storage, `?:`, `&&`, `||` and the comma (clang folds `1 ? 3 : *p`), any other
// token or a window that ends first say no. linux/swab.h's __swab16p asks of `*p` and `(__u32)(*p)`. (A volatile read
// is an effect: clang and the full pipeline answer 0 and don't evaluate it, as the path doesn't.)
static __attribute__((noinline, cold)) bool tape_cc_constant_p_runtime(TapeCC* cc)
{
    uint32_t depth = 1;
    uint32_t i = cc->pos + 1u;
    uint32_t previous = TAPE_LPAREN;
    // (Whether the token before is a cast's `)`, and whether it is a typedef's name a cast names.)
    bool cast = false;
    bool type_name = false;
    bool names = false;
    bool pure = true;
    while (pure && depth != 0)
    {
        const uint32_t kind = cc->kinds[i];
        bool named_type = false;
        if (kind == TAPE_LPAREN)
        {
            pure = previous != TAPE_IDENT && previous != TAPE_RBRACKET && (previous != TAPE_RPAREN || cast);
            depth += 1;
        }
        else if (kind == TAPE_RPAREN)
        {
            depth -= 1;
        }
        else if (kind == TAPE_IDENT)
        {
            const TapeValue binding = cc->bindings[cc->data[i]];
            const uint32_t cls = tape_cc_class(cc, binding.type);
            const bool variable = (tape_cc_own_qualifiers(binding.type) & BUSTER_TAPE_QUALIFIER_CONST) == 0 || (binding.sym & BUSTER_TAPE_LOCAL_PARAM) != 0;
            // (Not an array: a const one's elements are const, which its own qualifiers don't say.)
            const bool typed = tape_class_in(cls, BUSTER_TAPE_CLASSES_ARITHMETIC) || cls == TAPE_CLASS_PTR;
            named_type = binding.kind == TAPE_VALUE_TYPEDEF;
            pure = named_type ? previous == TAPE_LPAREN && cc->kinds[i + 1u] == TAPE_RPAREN && typed : binding.kind == TAPE_VALUE_LOCAL && typed && variable;
            names = names || !named_type;
        }
        else
        {
            pure = BUSTER_TAPE_KIND_INT(kind) || kind == TAPE_NUMBER || kind == TAPE_TILDE || kind == TAPE_BANG || kind == TAPE_LBRACKET || kind == TAPE_RBRACKET ||
                   (kind >= TAPE_STAR && kind <= TAPE_NE && kind != TAPE_AMP) || (kind >= TAPE_KW_CHAR && kind <= TAPE_KW_BOOL);
        }
        cast = kind == TAPE_RPAREN && (type_name || (previous >= TAPE_KW_CHAR && previous <= TAPE_KW_BOOL));
        type_name = named_type;
        previous = kind;
        i += 1u;
    }
    return pure && names;
}

// __builtin_constant_p's answer (#4122). Its argument was read into code that isn't kept, from the callee's `sym` in it,
// as a constant expression's (TAPE_KW_CONSTANT_P). The full pipeline answers as clang -O0 does: 1 for an operand it
// folds (an arithmetic constant, a null pointer constant or an integer cast to a pointer, a string literal itself), 0
// for any other, and it evaluates an integer or floating operand it doesn't fold (not one with an effect, not one of
// another type). The path answers where it is sure of that answer: the argument made no code, so that what the full
// pipeline may evaluate is at most a named object's read, which nothing sees; and its value is a constant or a string
// literal (1), or a local scalar or array, an object's or a function's address, or a global pointer, array or function
// (0). An argument whose code reads only parameters and variables clang's evaluator can't, every operand evaluated
// (tape_cc_constant_p_runtime: `*p`, `(__u32)(*p)`), is 0 too, its loads nothing sees. Anything else leaves the unit:
// code (an effect, a call, a load through another pointer; a value the path folds and the full pipeline doesn't, as a
// string literal's element), a global integer (the full pipeline reads it, and its symbol may be weak or undefined), a
// const object's value but a parameter's (clang reads a constant initializer, the full pipeline doesn't: they answer 1
// and 0; a parameter has none, BUSTER_TAPE_LOCAL_PARAM), a constant after what TapeCC.unseen marks (a comma's left
// operand that isn't a constant, where clang's fold stops, and a volatile read the code skipped, an effect), an address
// within a string literal.
//
// In the program's floating-point environment (FENV_ACCESS or strict exceptions, #4248) clang's evaluator folds a
// floating operation only where its result is exact, and an argument it doesn't fold and that has no effect is
// evaluated, its operations raising their flags at run time. An argument tape_cc_constant_p_live finds without an
// effect was compiled into kept code where only exact operations folded (TapeCC.fp_query): a constant with nothing
// unseen is 1, anything else 0, its code kept and its value discarded. Read the other way there, an argument the path
// would answer 1 for leaves: the fold may not have been exact.
static __attribute__((noinline, cold)) TapeValue tape_cc_constant_p(TapeCC* cc, const TapeValue* callee, TapeValue* args, uint32_t argc)
{
    const uint32_t strings = cc->compiled->section_syms[TAPE_SECTION_STRINGS];
    const uint32_t unseen = cc->unseen;
    const bool live = (callee->index & 4u) != 0;
    cc->unseen = callee->index & 1u;
    cc->constant_p = ((uint32_t)callee->index >> 1) & 1u;
    int64_t answer = -1;
    if (live)
    {
        // (A constant after a comma's left operand that isn't one is clang's code's constant where nothing it
        // computes is a floating operation, which only the argument's folds, TapeCC.fp_folded, can tell.)
        const uint32_t cls = argc == 1u ? tape_cc_class(cc, args->type) : TAPE_CLASS_VOID;
        const bool constant = argc == 1u && args->kind == TAPE_VALUE_IMM && tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH);
        if (constant && unseen != 0 && cc->fp_folded != 0)
        {
            tape_cc_bail(cc, "__builtin_constant_p of a constant after a comma under FENV_ACCESS or strict exceptions, whose argument folded a floating operation");
        }
        answer = argc != 1u ? -1 : (int64_t)constant;
        cc->fp_query -= 1;
        cc->fp_folded = ((uint32_t)callee->index >> 4) & 1u;
    }
    else if (argc == 1u && cc->cp == cc->compiled->scratch + callee->sym)
    {
        const TapeValue* const v = args;
        const uint32_t kind = v->kind;
        const uint32_t cls = tape_cc_class(cc, v->type);
        // (A string literal's array, not yet its address: not __func__'s, whose elements are const.)
        const bool literal = kind == TAPE_VALUE_GLOBAL && v->sym == strings && cls == TAPE_CLASS_ARRAY && (v->flags & BUSTER_TAPE_VALUE_TEMPORARY) == 0 &&
                             cc->types[v->type >> BUSTER_TAPE_TYPE_SHIFT].inner == BUSTER_TAPE_T_CHAR;
        // (Not a const object's value: clang reads a constant initializer, the full pipeline doesn't. A parameter has
        // none, const or not: linux/swab.h's __swab asks of its const one.)
        const bool variable = (tape_cc_own_qualifiers(v->type) & BUSTER_TAPE_QUALIFIER_CONST) == 0;
        const bool parameter = kind == TAPE_VALUE_LOCAL && (v->sym & BUSTER_TAPE_LOCAL_PARAM) != 0;
        const bool local = kind == TAPE_VALUE_LOCAL && ((tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH) && (variable || parameter)) || cls == TAPE_CLASS_ARRAY);
        const bool address = kind == TAPE_VALUE_ADDR_LOCAL || (kind == TAPE_VALUE_ADDR_GLOBAL && v->sym != strings);
        const bool global = kind == TAPE_VALUE_GLOBAL && v->sym != strings && ((cls == TAPE_CLASS_PTR && variable) || cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_FUNCTION);
        if (((kind == TAPE_VALUE_IMM && tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH)) || literal) && unseen == 0)
        {
            answer = 1;
        }
        else if (local || address || global)
        {
            answer = 0;
        }
    }
    // (An argument whose every operand is evaluated and that reads a parameter or a variable clang can't: clang and the
    // full pipeline answer 0, the full pipeline evaluating it, a load nothing sees, tape_cc_constant_p_runtime.)
    if (answer < 0 && argc == 1u && (callee->index & 32u) != 0 && args->kind != TAPE_VALUE_IMM)
    {
        answer = 0;
    }
    if (answer == 1 && !live && (callee->index & 8u) != 0)
    {
        tape_cc_bail(cc, "__builtin_constant_p of a constant under FENV_ACCESS or strict exceptions, whose fold the path doesn't know exact");
    }
    if (answer < 0)
    {
        tape_cc_bail(cc, "__builtin_constant_p of an operand the path can't answer as the full pipeline does");
        answer = 0;
    }
    // The argument's registers go back in the code that isn't kept, and its symbols aren't referred to: the full
    // pipeline's object has no reference to them either.
    for (uint32_t i = 0; i < argc; i += 1)
    {
        tape_cc_discard(cc, args + i);
        args[i].kind = TAPE_VALUE_VOID;
    }
    if (!live)
    {
        cc->constant -= 1;
        tape_cc_dead_leave(cc);
    }
    // (A value without an effect: unused, it is -Wunused-value's, as a const function's result is.)
    cc->last = 0;
    return (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = answer };
}

// A variadic list as va_start, va_end and va_copy take it (#4291): __builtin_va_list itself, an array of one element,
// or a pointer to that element, which is what a parameter of the type decays to. Clang rejects anything else, so the
// unit leaves the path (the caller's reason names this check), as the full pipeline's error is its own.
static bool tape_cc_va_list_arg(TapeCC* cc, const TapeValue* v)
{
    bool result = v->type == BUSTER_TAPE_T_VA_LIST;
    if (!result && tape_cc_class(cc, v->type) == TAPE_CLASS_PTR)
    {
        result = tape_cc_pointee(cc, v->type) == BUSTER_TAPE_TYPE(TAPE_BASIC_VA_TAG);
    }
    return result;
}

static __attribute__((noinline)) void tape_cc_builtin(TapeCC* cc, TapeValue* callee, TapeValue* args, uint32_t argc)
{
    const uint32_t builtin = (uint32_t)callee->imm;
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    if (__builtin_expect((callee->flags & BUSTER_TAPE_VALUE_HINT) != 0, 0))
    {
        tape_cc_hint_close(cc, callee, args, argc);
    }
    switch (builtin)
    {
        case TAPE_BUILTIN_VA_START:
        {
            if (argc != 2u)
            {
                tape_cc_bail(cc, "a variadic builtin without its arguments");
            }
            else if (cc->va_save == 0)
            {
                tape_cc_bail(cc, "va_start outside a variadic function");
            }
            else if (!tape_cc_va_list_arg(cc, args))
            {
                tape_cc_bail(cc, "a variadic builtin's list isn't a va_list");
            }
            else
            {
                const uint32_t cls = tape_cc_decay(cc, args);
                tape_cc_to_reg(cc, args, cls);
                const uint32_t list = args->reg;
                TapeValue field = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IND, .reg = (uint8_t)list };
                tape_x_mov_mi(cc, &field, (int32_t)(cc->va_gp * 8u), 4);
                field.disp = 4;
                tape_x_mov_mi(cc, &field, (int32_t)(48u + cc->va_fp * 16u), 4);
                tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, (int32_t)cc->va_stack);
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, list, 8);
                tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, cc->va_save);
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, list, 16);
            }
            break;
        }
        case TAPE_BUILTIN_VA_END:
            if (argc != 1u)
            {
                tape_cc_bail(cc, "a variadic builtin without its arguments");
            }
            else if (!tape_cc_va_list_arg(cc, args))
            {
                tape_cc_bail(cc, "a variadic builtin's list isn't a va_list");
            }
            break;
        case TAPE_BUILTIN_VA_COPY:
        {
            if (argc != 2u)
            {
                tape_cc_bail(cc, "a variadic builtin without its arguments");
            }
            else if (!tape_cc_va_list_arg(cc, args) || !tape_cc_va_list_arg(cc, args + 1))
            {
                tape_cc_bail(cc, "a variadic builtin's list isn't a va_list");
            }
            else
            {
                tape_cc_deref(cc, args, false);
                tape_cc_deref(cc, args + 1, false);
                tape_cc_copy_record(cc, args, args + 1, 24);
            }
            break;
        }
        case TAPE_BUILTIN_EXPECT:
        {
            if (argc != 2u)
            {
                tape_cc_bail(cc, "__builtin_expect without its two arguments");
            }
            else
            {
                // (Its second argument was dropped where its code isn't kept, tape_cc_hint_close.) A pointer, or
                // anything but an arithmetic value, passed as its long is clang's error (#4332).
                const uint32_t cls = tape_cc_decay(cc, args);
                if (__builtin_expect(!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR) || cls == TAPE_CLASS_PTR, 0))
                {
                    tape_cc_bail(cc, "__builtin_expect of a value that isn't arithmetic");
                }
                if ((args->kind == TAPE_VALUE_IMM && tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT)) ||
                    (args[1].kind != TAPE_VALUE_VOID && tape_class_in(tape_cc_class(cc, args[1].type), BUSTER_TAPE_CLASSES_FLOAT)))
                {
                    tape_cc_bail_warning(cc, "a floating constant passed to __builtin_expect (-Wliteral-conversion)");
                }
                if (args->kind == TAPE_VALUE_FLAGS)
                {
                    tape_cc_flags_to_reg(cc, args);
                }
                tape_cc_convert(cc, args, cls, BUSTER_TAPE_T_LONG);
                result = args[0];
                args[0].kind = TAPE_VALUE_VOID;
            }
            break;
        }
        case TAPE_BUILTIN_INFF:
        case TAPE_BUILTIN_INF:
        case TAPE_BUILTIN_INFL:
            if (argc != 0)
            {
                tape_cc_bail(cc, "an infinity builtin's argument count");
            }
            else if (builtin == TAPE_BUILTIN_INFL)
            {
                result = (TapeValue){ .type = BUSTER_TAPE_T_LDOUBLE, .kind = TAPE_VALUE_IMM, .imm = tape_cc_f80_constant(cc, __builtin_infl()) };
            }
            else
            {
                result = (TapeValue){ .type = builtin == TAPE_BUILTIN_INFF ? BUSTER_TAPE_T_FLOAT : BUSTER_TAPE_T_DOUBLE, .kind = TAPE_VALUE_IMM, .imm = tape_double_imm(__builtin_inf()) };
            }
            break;
        case TAPE_BUILTIN_NANF:
        case TAPE_BUILTIN_NAN:
        case TAPE_BUILTIN_NANL:
        case TAPE_BUILTIN_NANS:
        case TAPE_BUILTIN_NANSL:
        case TAPE_BUILTIN_NANSF:
        {
            // Folded where clang folds it: its argument a string literal whose bytes are a payload (#4209). Another
            // pointer is a call of nan, nanf or nanl at run time, which the paths behind this one make. A signaling
            // one's (#4252: c_check_fp_actions_test.c's) has the quiet bit clear, and a zero payload is the bit below
            // it, as clang's (APFloat's getSNaN); a float's is kept as the double that widens its bits (tape_imm_float).
            const bool signaling = builtin == TAPE_BUILTIN_NANS || builtin == TAPE_BUILTIN_NANSL || builtin == TAPE_BUILTIN_NANSF;
            const bool literal = argc == 1u && tape_cc_string_literal(cc, args);
            const uint8_t* const text = literal ? cc->compiled->sections[TAPE_SECTION_STRINGS].bytes + args[0].disp : NULL;
            const uint32_t length = literal ? cc->types[args[0].type >> BUSTER_TAPE_TYPE_SHIFT].count - 1u : 0u;
            unsigned __int128 wide_payload = 0;
            const bool parsed = literal && tape_nan_payload(text, length, &wide_payload);
            const uint64_t payload = (uint64_t)wide_payload;
            const uint32_t cls = argc == 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
            if (cls != TAPE_CLASS_PTR)
            {
                tape_cc_bail(cc, "a NaN builtin without a valid payload argument");
            }
            else if (!literal)
            {
                tape_cc_bail(cc, "a NaN builtin whose payload isn't a string literal: a call at run time");
            }
            else if (!parsed)
            {
                tape_cc_bail(cc, "a NaN builtin whose payload string clang doesn't read: a call at run time");
            }
            if (builtin == TAPE_BUILTIN_NANL || builtin == TAPE_BUILTIN_NANSL)
            {
                // The x87 significand: its integer bit, the quiet bit below it, the payload below that.
                const uint64_t bits = payload & ((UINT64_C(1) << 62) - 1u);
                const uint64_t significand = signaling ? UINT64_C(0x8000000000000000) | (bits != 0 ? bits : UINT64_C(1) << 61)
                                                       : UINT64_C(0xc000000000000000) | bits;
                const uint16_t exponent = 0x7fff;
                uint8_t bytes[sizeof(long double)] = { 0 };
                memcpy(bytes, &significand, sizeof(significand));
                memcpy(bytes + sizeof(significand), &exponent, sizeof(exponent));
                long double value = 0;
                memcpy(&value, bytes, sizeof(value));
                result = (TapeValue){ .type = BUSTER_TAPE_T_LDOUBLE, .kind = TAPE_VALUE_IMM, .imm = tape_cc_f80_constant(cc, value) };
            }
            else if (builtin == TAPE_BUILTIN_NANF || builtin == TAPE_BUILTIN_NANSF)
            {
                // A float's NaN, kept as the double that widens its bits as they are (a signaling one too, whose
                // hardware widening would quiet it), which tape_imm_float narrows back to these bits.
                const uint64_t low = payload & ((UINT64_C(1) << 22) - 1u);
                const uint64_t significand = signaling ? (low != 0 ? low : UINT64_C(1) << 21) : (UINT64_C(1) << 22) | low;
                const int64_t bits = (int64_t)(UINT64_C(0x7ff0000000000000) | (significand << 29));
                result = (TapeValue){ .type = BUSTER_TAPE_T_FLOAT, .kind = TAPE_VALUE_IMM, .imm = bits };
            }
            else
            {
                const uint64_t low = payload & ((UINT64_C(1) << 51) - 1u);
                const uint64_t bits = signaling ? UINT64_C(0x7ff0000000000000) | (low != 0 ? low : UINT64_C(1) << 50) : UINT64_C(0x7ff8000000000000) | low;
                double value = 0;
                memcpy(&value, &bits, sizeof(value));
                result = (TapeValue){ .type = BUSTER_TAPE_T_DOUBLE, .kind = TAPE_VALUE_IMM, .imm = tape_double_imm(value) };
            }
            break;
        }
        case TAPE_BUILTIN_CLZ:
        case TAPE_BUILTIN_CLZLL:
        case TAPE_BUILTIN_CTZ:
        case TAPE_BUILTIN_CTZLL:
        case TAPE_BUILTIN_BSWAP16:
        case TAPE_BUILTIN_BSWAP32:
        case TAPE_BUILTIN_BSWAP64:
        {
            if (argc != 1u)
            {
                tape_cc_bail(cc, "a bit builtin without its argument");
            }
            else
            {
                const bool wide = builtin == TAPE_BUILTIN_CLZLL || builtin == TAPE_BUILTIN_CTZLL || builtin == TAPE_BUILTIN_BSWAP64;
                const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
                const uint32_t cls = tape_cc_decay(cc, args);
                const uint32_t swapped = builtin == TAPE_BUILTIN_BSWAP64 ? BUSTER_TAPE_T_ULONG : (builtin == TAPE_BUILTIN_BSWAP32 ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT));
                const uint64_t limit = wide ? UINT64_MAX : builtin == TAPE_BUILTIN_BSWAP16 ? 65535u : UINT32_MAX;
                if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
                {
                    tape_cc_bail(cc, "a bit builtin of a value that isn't an integer");
                }
                else if (args->kind == TAPE_VALUE_IMM && !cc->request->quiet && (args->imm < 0 || (uint64_t)args->imm > limit))
                {
                    tape_cc_bail_warning(cc, "a bit builtin's constant argument outside its unsigned parameter (-Wconstant-conversion)");
                }
                else if (args->kind == TAPE_VALUE_IMM && builtin >= TAPE_BUILTIN_CLZ && builtin <= TAPE_BUILTIN_CTZLL &&
                         ((uint64_t)args->imm & (wide ? UINT64_MAX : UINT64_C(0xffffffff))) != 0)
                {
                    // A count of a nonzero constant is a constant (#4252: main_unit_types.c's _Static_asserts), as clang
                    // folds it; a zero's is no constant to clang, and stays code.
                    const uint64_t value = (uint64_t)args->imm & (wide ? UINT64_MAX : UINT64_C(0xffffffff));
                    const int64_t count = builtin == TAPE_BUILTIN_CLZ || builtin == TAPE_BUILTIN_CLZLL ? (int64_t)__builtin_clzll(value) - (wide ? 0 : 32) : (int64_t)__builtin_ctzll(value);
                    result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = count };
                    args[0].kind = TAPE_VALUE_VOID;
                }
                else if (args->kind == TAPE_VALUE_IMM && builtin >= TAPE_BUILTIN_BSWAP16 && builtin <= TAPE_BUILTIN_BSWAP64)
                {
                    // A constant's swap is a constant (#4252), as clang folds it, an integer constant expression's too
                    // (`_Static_assert(__builtin_bswap16(0x1234) == 0x3412, "")`): its argument converted to the
                    // parameter's type, unsigned and of the swap's width, first.
                    const uint64_t value = (uint64_t)args->imm;
                    const uint64_t folded = builtin == TAPE_BUILTIN_BSWAP64 ? __builtin_bswap64(value)
                                            : builtin == TAPE_BUILTIN_BSWAP32 ? (uint64_t)__builtin_bswap32((uint32_t)value)
                                                                              : (uint64_t)__builtin_bswap16((uint16_t)value);
                    result = (TapeValue){ .type = swapped, .kind = TAPE_VALUE_IMM, .imm = (int64_t)folded };
                    args[0].kind = TAPE_VALUE_VOID;
                }
                else
                {
                    tape_cc_arith_reg(cc, args, cls, wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
                    const uint32_t reg = args->reg;
                    if (builtin == TAPE_BUILTIN_CLZ || builtin == TAPE_BUILTIN_CLZLL)
                    {
                        tape_x_rr(cc, 0xbd | BUSTER_TAPE_X_0F | w, reg, reg);
                        tape_x_alu_ri(cc, TAPE_ALU_XOR, reg, wide ? 63 : 31, false);
                    }
                    else if (builtin == TAPE_BUILTIN_CTZ || builtin == TAPE_BUILTIN_CTZLL)
                    {
                        tape_x_rr(cc, 0xbc | BUSTER_TAPE_X_0F | w, reg, reg);
                    }
                    else if (builtin == TAPE_BUILTIN_BSWAP16)
                    {
                        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_66, 0, reg);
                        tape_x_imm8(cc, 8);
                        tape_x_rr(cc, 0xb7 | BUSTER_TAPE_X_0F, reg, reg);
                    }
                    else
                    {
                        // bswap reg: 0F C8+r.
                        uint8_t* p = cc->cp;
                        const uint32_t rex = 0x40u | (wide ? 8u : 0u) | (reg >> 3);
                        p[0] = (uint8_t)rex;
                        p += rex != 0x40u;
                        p[0] = 0x0f;
                        p[1] = (uint8_t)(0xc8u | (reg & 7u));
                        cc->cp = p + 2;
                    }
                    result = args[0];
                    result.type = builtin == TAPE_BUILTIN_BSWAP64 ? BUSTER_TAPE_T_ULONG : (builtin == TAPE_BUILTIN_BSWAP32 ? BUSTER_TAPE_T_UINT : (builtin == TAPE_BUILTIN_BSWAP16 ? BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT) : BUSTER_TAPE_T_INT));
                    result.flags = 0;
                    args[0].kind = TAPE_VALUE_VOID;
                }
            }
            break;
        }
        case TAPE_BUILTIN_ATOMIC_LOAD:
        case TAPE_BUILTIN_ATOMIC_STORE:
        {
            // A load or a store of an aligned scalar is atomic by itself; a sequentially consistent store is
            // followed by a fence. An order known only when the code runs is seq_cst's (tape_cc_atomic_orders).
            const bool is_store = builtin == TAPE_BUILTIN_ATOMIC_STORE;
            const uint32_t order_at = is_store ? 2u : 1u;
            int32_t order = 0;
            if (argc != order_at + 1u || tape_cc_decay(cc, args) != TAPE_CLASS_PTR)
            {
                tape_cc_bail(cc, "an atomic builtin the path doesn't make");
            }
            else if (!tape_cc_atomic_orders(cc, args + order_at, 1u, is_store ? BUSTER_TAPE_ORDER_STORE : BUSTER_TAPE_ORDER_LOAD))
            {
                // clang converts a floating or wider order (#4295): its int value is the one that picks the fence.
                tape_cc_bail(cc, is_store ? "an atomic store whose order isn't an int" : "an atomic builtin the path doesn't make");
            }
            else
            {
                tape_cc_deref(cc, args, false);
                const uint32_t cls = tape_cc_class(cc, args->type);
                if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
                {
                    tape_cc_bail(cc, "an atomic builtin on an object that isn't an integer or a pointer");
                }
                else if (is_store && (tape_cc_own_qualifiers(args->type) & BUSTER_TAPE_QUALIFIER_CONST) != 0)
                {
                    // clang's error: the address must point to a non-const object (#4214).
                    tape_cc_bail(cc, "an atomic store to a const object");
                }
                else if (is_store && (cls == TAPE_CLASS_PTR ? tape_cc_decay(cc, args + 1) != TAPE_CLASS_PTR && !tape_cc_atomic_null(cc, args) : !tape_class_in(tape_cc_decay(cc, args + 1), BUSTER_TAPE_CLASSES_INTEGER)))
                {
                    // Only an integer's store, or a pointer's store of a pointer or of a null pointer constant, takes
                    // the path (#4377).
                    tape_cc_bail(cc, "an atomic store of a value that isn't an integer, or a pointer of another type");
                }
                else if (is_store && !tape_cc_order_int(cc, args + order_at, &order))
                {
                    // clang converts a floating or wider order (#4295): its int value is the one that picks the fence.
                    tape_cc_bail(cc, "an atomic store whose order isn't an int");
                }
                else if (!is_store && tape_class_in(tape_cc_class(cc, args[order_at].type), BUSTER_TAPE_CLASSES_FLOAT))
                {
                    tape_cc_bail_warning(cc, "a floating constant as an atomic memory order (-Wliteral-conversion)");
                }
                else if (is_store)
                {
                    // A pointer's value takes the object's type by the assignment's conversion: clang's diagnostic for an
                    // incompatible pointer, which the check leaves to the full pipeline (#4377).
                    if (cls == TAPE_CLASS_PTR && BUSTER_TAPE_POINTERS_DIFFER(args[1].type, args->type, TAPE_CLASS_PTR))
                    {
                        tape_cc_qualifier_check(cc, args + 1, args->type);
                    }
                    tape_cc_atomic_operand(cc, callee, tape_class_sizes[cls]);
                    tape_cc_store(cc, args, args + 1);
                    args[1].kind = TAPE_VALUE_VOID;
                    if (order == 5)
                    {
                        tape_x_byte(cc, 0x0f);
                        tape_x_byte(cc, 0xae);
                        tape_x_byte(cc, 0xf0);
                    }
                }
                else
                {
                    tape_cc_atomic_operand(cc, callee, tape_class_sizes[cls]);
                    tape_cc_to_reg(cc, args, cls);
                    result = args[0];
                    args[0].kind = TAPE_VALUE_VOID;
                }
            }
            break;
        }
        case TAPE_BUILTIN_PREFETCH:
            // The hint emits no instruction, but still takes an address and up to two integer constants (#4123, #4290).
            tape_cc_prefetch(cc, callee, args, argc);
            break;
        case TAPE_BUILTIN_BIT_CAST:
            result = tape_cc_bit_cast(cc, callee, args, argc);
            break;
        case TAPE_BUILTIN_POPCOUNT:
        case TAPE_BUILTIN_POPCOUNTLL:
        case TAPE_BUILTIN_ROTL32:
        case TAPE_BUILTIN_ROTL64:
        case TAPE_BUILTIN_ROTR32:
        case TAPE_BUILTIN_ROTR64:
        case TAPE_BUILTIN_ATOMIC_ADD_FETCH:
        case TAPE_BUILTIN_ATOMIC_SUB_FETCH:
        case TAPE_BUILTIN_ATOMIC_FETCH_ADD:
        case TAPE_BUILTIN_ATOMIC_FETCH_SUB:
        case TAPE_BUILTIN_ATOMIC_EXCHANGE:
        case TAPE_BUILTIN_ATOMIC_COMPARE_EXCHANGE:
        case TAPE_BUILTIN_ATOMIC_FETCH_OR:
        case TAPE_BUILTIN_ATOMIC_FETCH_AND:
        case TAPE_BUILTIN_ATOMIC_FETCH_XOR:
        case TAPE_BUILTIN_ATOMIC_OR_FETCH:
        case TAPE_BUILTIN_ATOMIC_AND_FETCH:
        case TAPE_BUILTIN_ATOMIC_XOR_FETCH:
        case TAPE_BUILTIN_ATOMIC_FETCH_MIN:
        case TAPE_BUILTIN_ATOMIC_FETCH_MAX:
        case TAPE_BUILTIN_ATOMIC_MIN_FETCH:
        case TAPE_BUILTIN_ATOMIC_MAX_FETCH:
        case TAPE_BUILTIN_ISNAN:
            result = tape_cc_builtin_more(cc, builtin, args, argc);
            break;
        case TAPE_BUILTIN_SYNCHRONIZE:
            if (argc != 0)
            {
                tape_cc_bail(cc, "a synchronization builtin's argument count");
            }
            else
            {
                // mfence.
                tape_x_byte(cc, 0x0f);
                tape_x_byte(cc, 0xae);
                tape_x_byte(cc, 0xf0);
            }
            break;
        case TAPE_BUILTIN_CONSTANT_P:
            result = tape_cc_constant_p(cc, callee, args, argc);
            break;
        case TAPE_BUILTIN_ASSUME:
            // Its operand was checked and dropped where its code isn't kept (tape_cc_hint_close): nothing is made.
            break;
        case TAPE_BUILTIN_UNREACHABLE:
        case TAPE_BUILTIN_TRAP:
            if (argc != 0)
            {
                tape_cc_bail(cc, "a terminating builtin's argument count");
            }
            else
            {
                tape_x_byte(cc, 0x0f);
                tape_x_byte(cc, 0x0b);
            }
            break;
        default:
            if (builtin >= TAPE_BUILTIN_ROW)
            {
                result = tape_cc_builtin_row(cc, builtin & TAPE_BUILTIN_ROW_INDEX, args, argc, callee->sym);
            }
            else if (builtin >= TAPE_BUILTIN_LEAF)
            {
                result = tape_cc_builtin_leaf(cc, builtin & TAPE_BUILTIN_LEAF_INDEX, args, argc);
            }
            else if (builtin >= TAPE_BUILTIN_LATE)
            {
                result = tape_cc_builtin_late_call(cc, builtin - TAPE_BUILTIN_LATE, args, argc, callee->sym);
            }
            else if (builtin >= TAPE_BUILTIN_VECTOR)
            {
                result = tape_cc_builtin_vector(cc, builtin - TAPE_BUILTIN_VECTOR, args, argc);
            }
            else
            {
                tape_cc_bail(cc, "a builtin the path doesn't make");
            }
            break;
    }
    for (uint32_t i = 0; i < argc; i += 1)
    {
        if (args[i].kind != TAPE_VALUE_VOID)
        {
            tape_cc_discard(cc, args + i);
        }
    }
    cc->vtop = callee;
    *callee = result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Operators.

// A conditional's arm that is a local's address (a pointer's ADDR_LOCAL, or an array object that decays to one). The
// join keeps no kind for such an arm, so the arm sets cc->stack_arm where it is seen, before it is loaded into a
// register; a return of a pointer that reads it refuses (-Wreturn-stack-address, #4331), a conditional that isn't
// returned doesn't.
static __attribute__((noinline)) bool tape_cc_stack_arm(TapeCC* cc, const TapeValue* v)
{
    const uint32_t cls = tape_cc_class(cc, v->type);

    return (cls == TAPE_CLASS_PTR && v->kind == TAPE_VALUE_ADDR_LOCAL) ||
           (cls == TAPE_CLASS_ARRAY && (v->kind == TAPE_VALUE_LOCAL || v->kind == TAPE_VALUE_IND_SLOT));
}

// A conditional whose result is an object (a long double, a __float128 or a 128-bit integer: `type`) after a first arm
// of a narrower arithmetic type, which waits in its own register (op->c, its class above it: a general register, an XMM
// one, or a long double's address), as `nan ? 0 : quad` (#4252, c_check_actions.c). The second arm `y` of class `cy` is
// converted to the result, to memory, and its address goes into a general register `r` (the first arm's own where that
// is one); a jump over follows. The first arm's jump (op->b) lands past it, where the first arm is converted the same
// way on its own path and its address goes into `r` too. Each path's registers are the join's but for that.
static __attribute__((noinline, cold)) void tape_cc_arm_join_widened(TapeCC* cc, TapeValue* x, TapeValue* y, uint32_t cy, const TapeOp* op, uint32_t type)
{
    const uint32_t xr = op->c & 0xffu;
    const uint32_t cx = (op->c >> 8) & 0xffu;
    const uint32_t to = tape_cc_class(cc, type);
    const bool general = tape_class_in(cx, BUSTER_TAPE_CLASSES_GP) || cx == TAPE_CLASS_F80;
    // The second arm's path.
    if (y->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, y);
    }
    if (cy != to)
    {
        tape_cc_convert(cc, y, cy, type);
    }
    if (to == TAPE_CLASS_F80)
    {
        tape_cc_f80_to_memory(cc, y);
    }
    else
    {
        tape_cc_wide_to_memory(cc, y);
    }
    tape_cc_address(cc, y);
    // (A register no spill frees: a spill here would be the second arm's path's alone.)
    if (!general && (cc->gp_free & BUSTER_TAPE_GP_TEMPS) == 0)
    {
        tape_cc_bail(cc, "a conditional's join without a free register for its object's address");
    }
    const uint32_t r = general ? xr : tape_cc_gp_alloc(cc);
    tape_cc_load_into(cc, y, TAPE_CLASS_PTR, TAPE_CLASS_PTR, r);
    cc->gp_free &= ~(1u << r);
    y->kind = TAPE_VALUE_VOID;
    x->kind = TAPE_VALUE_VOID;
    const uint32_t gp_joined = cc->gp_free;
    const uint32_t xmm_joined = cc->xmm_free;
    const uint32_t over = tape_cc_jump(cc, 0);
    // The first arm's path: its value in its register (r is free there but where it is that register).
    tape_cc_patch_chain(cc, op->b, tape_cc_here(cc));
    TapeValue first = { .type = cx == TAPE_CLASS_F80 ? BUSTER_TAPE_T_LDOUBLE : tape_class_types[cx], .reg = (uint8_t)xr };
    if (cx == TAPE_CLASS_F80)
    {
        first.kind = TAPE_VALUE_IND;
    }
    else if (general)
    {
        first.kind = TAPE_VALUE_REG;
    }
    else
    {
        first.kind = TAPE_VALUE_XMM;
        cc->gp_free |= 1u << r;
        cc->xmm_free &= ~(1u << xr);
    }
    tape_cc_convert(cc, &first, cx, type);
    if (to == TAPE_CLASS_F80)
    {
        tape_cc_f80_to_memory(cc, &first);
    }
    else
    {
        tape_cc_wide_to_memory(cc, &first);
    }
    tape_cc_address(cc, &first);
    tape_cc_load_into(cc, &first, TAPE_CLASS_PTR, TAPE_CLASS_PTR, r);
    cc->gp_free = gp_joined;
    cc->xmm_free = xmm_joined;
    tape_cc_patch_chain(cc, over, tape_cc_here(cc));
    // (A value that is no object, as a record's from a conditional.)
    *x = (TapeValue){ .type = type, .kind = TAPE_VALUE_IND, .reg = (uint8_t)r, .flags = BUSTER_TAPE_VALUE_TEMPORARY };
}

// A conditional with a 128-bit arm (#4252, c_builtin.c's overflow folds), its second arm `y` of class `cy` and its
// first `x` waiting in register `op->c` as its 16 bytes' address (the first arm's case at the colon): the result is the
// usual arithmetic conversions' (an unsigned __int128 where either arm is one), an object whose address that register
// holds on both paths, as a long double's. A first arm of a narrower integer type is widened on its own path
// (tape_cc_arm_join_widened); an arm that isn't an integer leaves (wider: clang converts a floating one). A constant
// arm (`arms`, whose steps a value in memory can't keep) marks the value (BUSTER_TAPE_VALUE_WIDE_ARMS): a conversion
// of it to anything but a 128-bit type leaves (tape_cc_conversion_check), as one of the arms may change.
static __attribute__((noinline, cold)) void tape_cc_wide_arms(TapeCC* cc, TapeValue* x, TapeValue* y, uint32_t cy, const TapeOp* op, uint32_t arms)
{
    const uint32_t xr = op->c & 0xffu;
    const uint32_t cx = (op->c >> 8) & 0xffu;
    const uint32_t type = cx == TAPE_CLASS_U128 || cy == TAPE_CLASS_U128 ? BUSTER_TAPE_T_UINT128 : BUSTER_TAPE_T_INT128;
    const bool widened = tape_class_in(cx, BUSTER_TAPE_CLASSES_INTEGER) && tape_class_in(cy, BUSTER_TAPE_CLASSES_WIDE128);
    if (!(tape_class_in(cx, BUSTER_TAPE_CLASSES_WIDE128) || widened) || !tape_class_in(cy, BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASSES_INTEGER))
    {
        tape_cc_bail(cc, "a conditional of a 128-bit arm beside one that isn't an integer");
    }
    else if (widened)
    {
        tape_cc_arm_join_widened(cc, x, y, cy, op, type);
    }
    else
    {
        if (y->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, y);
        }
        if (!tape_class_in(cy, BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_convert(cc, y, cy, type);
        }
        tape_cc_wide_to_memory(cc, y);
        tape_cc_address(cc, y);
        tape_cc_load_into(cc, y, TAPE_CLASS_PTR, TAPE_CLASS_PTR, xr);
        cc->gp_free &= ~(1u << xr);
    }
    if (!widened)
    {
        tape_cc_patch_chain(cc, op->b, tape_cc_here(cc));
        // (A value that is no object, as a record's from a conditional.)
        *x = (TapeValue){ .type = type, .kind = TAPE_VALUE_IND, .reg = (uint8_t)xr, .flags = BUSTER_TAPE_VALUE_TEMPORARY };
    }
    x->flags |= (uint8_t)(arms != 0 ? BUSTER_TAPE_VALUE_WIDE_ARMS : 0u);
}

// A conditional whose condition is a constant: the arm that is its value, `v`, converted to the type the two arms
// make together (`(0 ? 1u : i)` is an unsigned int, `(1 ? f : 3)` a float, `(1 ? 1 : (__int128)0)` an __int128). The
// other arm's code isn't kept; its decayed type, class and whether it was a null pointer constant are, and the arms
// are joined, or refused, as where the condition isn't constant (#4206). The value is no object, as a register's isn't
// there: `(1 ? a : b) = 5` is clang's error.
static __attribute__((noinline)) void tape_cc_conditional_constant(TapeCC* cc, TapeValue* v, uint32_t other_type, uint32_t other_class, bool other_null)
{
    const uint32_t arithmetic = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT;
    const uint32_t cls = tape_cc_decay(cc, v);
    if (cls == TAPE_CLASS_VOID || other_class == TAPE_CLASS_VOID)
    {
        if (cls != TAPE_CLASS_VOID)
        {
            tape_cc_discard(cc, v);
            *v = (TapeValue){ .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
        }
    }
    else if (cls == TAPE_CLASS_F128 || other_class == TAPE_CLASS_F128)
    {
        // A __float128 arm beside an arithmetic one makes the result one (#4246).
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128)) || !tape_class_in(other_class, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128)))
        {
            tape_cc_bail(cc, "a conditional of a __float128 and an arm that isn't arithmetic");
        }
        else
        {
            tape_cc_convert(cc, v, cls, BUSTER_TAPE_T_FLOAT128);
        }
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128) || tape_class_in(other_class, BUSTER_TAPE_CLASSES_WIDE128))
    {
        // A 128-bit arm beside an integer makes the result a 128-bit integer, an unsigned one where either arm is.
        // Wider: one beside a floating arm or a pointer.
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) || !tape_class_in(other_class, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_bail(cc, "a conditional of a 128-bit integer and an arm that isn't an integer");
        }
        else
        {
            const uint32_t type = cls == TAPE_CLASS_U128 || other_class == TAPE_CLASS_U128 ? BUSTER_TAPE_T_UINT128 : BUSTER_TAPE_T_INT128;
            if (v->kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, v);
            }
            tape_cc_convert(cc, v, cls, type);
        }
    }
    else if ((tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX) || tape_class_in(other_class, BUSTER_TAPE_CLASSES_COMPLEX)) &&
             tape_class_in(cls, arithmetic | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX) &&
             tape_class_in(other_class, arithmetic | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX))
    {
        const uint32_t result = tape_complex_common_class(cls, other_class);
        if (cls != result)
        {
            if (v->kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, v);
            }
            tape_cc_convert(cc, v, cls, tape_class_types[result]);
        }
    }
    else if ((cls == TAPE_CLASS_F80 || other_class == TAPE_CLASS_F80) && tape_class_in(cls, arithmetic | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80)) &&
             tape_class_in(other_class, arithmetic | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80)))
    {
        // A long double arm makes the result one.
        if (cls != TAPE_CLASS_F80)
        {
            if (v->kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, v);
            }
            tape_cc_convert(cc, v, cls, BUSTER_TAPE_T_LDOUBLE);
        }
    }
    else if (tape_class_in(cls, arithmetic) && tape_class_in(other_class, arithmetic))
    {
        uint32_t result = TAPE_CLASS_F64;
        if (cls != TAPE_CLASS_F64 && other_class != TAPE_CLASS_F64)
        {
            const uint32_t pa = tape_class_promote(cls);
            const uint32_t pb = tape_class_promote(other_class);
            result = cls == TAPE_CLASS_F32 || other_class == TAPE_CLASS_F32 ? (uint32_t)TAPE_CLASS_F32 : (pa > pb ? pa : pb);
        }
        // (A floating result promoted under #pragma clang fp eval_method, tape_cc_fp_eval.)
        result = tape_class_in(result, BUSTER_TAPE_CLASSES_FLOAT) && tape_cc_fp_eval(cc) > result ? tape_cc_fp_eval(cc) : result;
        const uint32_t type = result == TAPE_CLASS_F80 ? BUSTER_TAPE_T_LDOUBLE : tape_arithmetic_type(result, v->type, other_type);
        if (result != cls)
        {
            if (v->kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, v);
            }
            tape_cc_convert(cc, v, cls, type);
        }
        // (An enum's arm, kept or not, as where the condition isn't constant.)
        if (tape_class_in(result, BUSTER_TAPE_CLASSES_INTEGER))
        {
            v->type = __builtin_expect((v->type | other_type) >= BUSTER_TAPE_ENUM_HANDLE, 0) ? tape_cc_enum_arms(cc, v->type, other_type, type) : type;
        }
    }
    else if (cls == TAPE_CLASS_PTR && other_class == TAPE_CLASS_PTR)
    {
        // As where the condition isn't constant: a null pointer constant takes the other arm's type; a pointer to
        // void makes the result one; both arms' qualifiers.
        const bool null = v->kind == TAPE_VALUE_IMM && v->imm == 0;
        if (null && !other_null)
        {
            v->type = other_type;
        }
        else if (!other_null)
        {
            v->type = tape_cc_pointer_join(cc, v->type, other_type);
        }
    }
    else if (other_class == TAPE_CLASS_PTR && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
    {
        // An integer beside a pointer: one that is no null pointer constant is -Wconditional-type-mismatch's (#4333).
        if (!(v->kind == TAPE_VALUE_IMM && v->imm == 0))
        {
            tape_cc_bail_warning(cc, BUSTER_TAPE_CONDITIONAL_MISMATCH_REASON);
        }
        if (v->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, v);
        }
        tape_cc_convert(cc, v, cls, other_type);
    }
    else if (cls == TAPE_CLASS_PTR && tape_class_in(other_class, BUSTER_TAPE_CLASSES_INTEGER))
    {
        // The pointer is the value, beside an integer that would have been one (the same warning's where it is no null
        // pointer constant).
        if (!other_null)
        {
            tape_cc_bail_warning(cc, BUSTER_TAPE_CONDITIONAL_MISMATCH_REASON);
        }
    }
    else if (cls == TAPE_CLASS_RECORD && other_class == TAPE_CLASS_RECORD)
    {
        if (!tape_cc_record_copy_compatible(cc, v->type, other_type))
        {
            tape_cc_bail(cc, "a conditional between different record types");
        }
    }
    else if ((cls == TAPE_CLASS_PTR && tape_class_in(other_class, BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80))) ||
             (other_class == TAPE_CLASS_PTR && tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80))))
    {
        tape_cc_bail(cc, "a conditional between pointer and floating types");
    }
    else
    {
        // A record beside a scalar (clang's incompatible operand types), and what else the path doesn't join.
        tape_cc_bail(cc, "a conditional whose arms' types the path doesn't join");
    }
    tape_cc_not_object(cc, v);
}

// The top operator applied to the values on top.
// Each binary operator's rules of the precedence clang questions (#3820), from TAPE_STAR: &, ^ and | with exactly one
// operand a comparison and neither a bitwise operator (-Wparentheses), << and >> with + or - an operand
// (-Wshift-op-parentheses), a comparison or & whose left operand is `!x` of a value not known to be a truth and whose
// right one isn't one either (-Wlogical-not-parentheses), and a relational comparison whose left operand is one, a
// chain (clang 23's error under -Wparentheses).
#define BUSTER_TAPE_RULE_BITWISE 1u
#define BUSTER_TAPE_RULE_SHIFT 2u
#define BUSTER_TAPE_RULE_NOT 4u
#define BUSTER_TAPE_RULE_CHAIN 8u
static const uint8_t tape_binary_rules[16] = {
    [TAPE_SHL - TAPE_STAR] = BUSTER_TAPE_RULE_SHIFT, [TAPE_SHR - TAPE_STAR] = BUSTER_TAPE_RULE_SHIFT,
    [TAPE_AMP - TAPE_STAR] = BUSTER_TAPE_RULE_BITWISE | BUSTER_TAPE_RULE_NOT, [TAPE_CARET - TAPE_STAR] = BUSTER_TAPE_RULE_BITWISE,
    [TAPE_PIPE - TAPE_STAR] = BUSTER_TAPE_RULE_BITWISE, [TAPE_LT - TAPE_STAR] = BUSTER_TAPE_RULE_NOT | BUSTER_TAPE_RULE_CHAIN,
    [TAPE_GT - TAPE_STAR] = BUSTER_TAPE_RULE_NOT | BUSTER_TAPE_RULE_CHAIN, [TAPE_LE - TAPE_STAR] = BUSTER_TAPE_RULE_NOT | BUSTER_TAPE_RULE_CHAIN,
    [TAPE_GE - TAPE_STAR] = BUSTER_TAPE_RULE_NOT | BUSTER_TAPE_RULE_CHAIN, [TAPE_EQ - TAPE_STAR] = BUSTER_TAPE_RULE_NOT, [TAPE_NE - TAPE_STAR] = BUSTER_TAPE_RULE_NOT,
};
// And the shape each makes (TapeCC.last).
static const uint16_t tape_binary_shapes[16] = {
    [TAPE_PLUS - TAPE_STAR] = BUSTER_TAPE_LAST_ADDITIVE, [TAPE_MINUS - TAPE_STAR] = BUSTER_TAPE_LAST_ADDITIVE,
    [TAPE_AMP - TAPE_STAR] = BUSTER_TAPE_LAST_BITWISE, [TAPE_CARET - TAPE_STAR] = BUSTER_TAPE_LAST_BITWISE, [TAPE_PIPE - TAPE_STAR] = BUSTER_TAPE_LAST_BITWISE,
    [TAPE_LT - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE | BUSTER_TAPE_LAST_RELATIONAL | BUSTER_TAPE_LAST_TRUTH,
    [TAPE_GT - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE | BUSTER_TAPE_LAST_RELATIONAL | BUSTER_TAPE_LAST_TRUTH,
    [TAPE_LE - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE | BUSTER_TAPE_LAST_RELATIONAL | BUSTER_TAPE_LAST_TRUTH,
    [TAPE_GE - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE | BUSTER_TAPE_LAST_RELATIONAL | BUSTER_TAPE_LAST_TRUTH,
    [TAPE_EQ - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE | BUSTER_TAPE_LAST_TRUTH, [TAPE_NE - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE | BUSTER_TAPE_LAST_TRUTH,
};
_Static_assert(TAPE_NE - TAPE_STAR < 16, "the binary operators' tables hold them");
// The operators whose operands tape_cc_operands_check looks at: the comparisons and <<.
#define BUSTER_TAPE_BINARY_OPERANDS ((1u << (TAPE_SHL - TAPE_STAR)) | (1u << (TAPE_LT - TAPE_STAR)) | (1u << (TAPE_GT - TAPE_STAR)) | \
                                     (1u << (TAPE_LE - TAPE_STAR)) | (1u << (TAPE_GE - TAPE_STAR)) | (1u << (TAPE_EQ - TAPE_STAR)) | (1u << (TAPE_NE - TAPE_STAR)))

// The shapes each operator's rules read in an operand: the reduction looks further only where one has them.
static const uint16_t tape_binary_triggers[16] = {
    [TAPE_SHL - TAPE_STAR] = BUSTER_TAPE_LAST_ADDITIVE, [TAPE_SHR - TAPE_STAR] = BUSTER_TAPE_LAST_ADDITIVE,
    [TAPE_AMP - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE | BUSTER_TAPE_LAST_NOT, [TAPE_CARET - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE,
    [TAPE_PIPE - TAPE_STAR] = BUSTER_TAPE_LAST_COMPARE, [TAPE_LT - TAPE_STAR] = BUSTER_TAPE_LAST_NOT | BUSTER_TAPE_LAST_RELATIONAL,
    [TAPE_GT - TAPE_STAR] = BUSTER_TAPE_LAST_NOT | BUSTER_TAPE_LAST_RELATIONAL, [TAPE_LE - TAPE_STAR] = BUSTER_TAPE_LAST_NOT | BUSTER_TAPE_LAST_RELATIONAL,
    [TAPE_GE - TAPE_STAR] = BUSTER_TAPE_LAST_NOT | BUSTER_TAPE_LAST_RELATIONAL, [TAPE_EQ - TAPE_STAR] = BUSTER_TAPE_LAST_NOT | BUSTER_TAPE_LAST_ADDRESS, [TAPE_NE - TAPE_STAR] = BUSTER_TAPE_LAST_NOT | BUSTER_TAPE_LAST_ADDRESS,
};

// The rules themselves, for operands `left` and `right` of `token`'s shapes: the unit leaves where one holds.
static __attribute__((noinline, cold)) void tape_cc_precedence_check(TapeCC* cc, uint32_t token, uint32_t left, uint32_t right)
{
    const uint32_t rules = tape_binary_rules[token - TAPE_STAR];
    const uint32_t either = left | right;
    const bool questioned = (rules & BUSTER_TAPE_RULE_BITWISE) != 0 && ((left ^ right) & BUSTER_TAPE_LAST_COMPARE) != 0 && (either & BUSTER_TAPE_LAST_BITWISE) == 0;
    const bool shifted = (rules & BUSTER_TAPE_RULE_SHIFT) != 0 && (either & BUSTER_TAPE_LAST_ADDITIVE) != 0;
    // (The right operand known to be a truth by its _Bool type too.)
    const bool negated = (rules & BUSTER_TAPE_RULE_NOT) != 0 && (left & BUSTER_TAPE_LAST_NOT) != 0 && (right & BUSTER_TAPE_LAST_TRUTH) == 0 &&
                         tape_cc_class(cc, cc->vtop->type) != TAPE_CLASS_BOOL;
    const bool chained = (rules & BUSTER_TAPE_RULE_CHAIN) != 0 && (left & BUSTER_TAPE_LAST_RELATIONAL) != 0;
    // (And an address clang knows isn't null compared with a null constant, -Wtautological-pointer-compare.)
    const TapeValue* const a = cc->vtop - 1;
    const TapeValue* const b = cc->vtop;
    const bool null = (token == TAPE_EQ || token == TAPE_NE) && (((left & BUSTER_TAPE_LAST_ADDRESS) != 0 && b->kind == TAPE_VALUE_IMM && b->imm == 0) ||
                                                                 ((right & BUSTER_TAPE_LAST_ADDRESS) != 0 && a->kind == TAPE_VALUE_IMM && a->imm == 0));
    // -w suppresses the precedence warnings and -Wtautological-pointer-compare, but clang rejects chained relational
    // comparisons even with -w.
    // A shift's alone is what the reporting variant says (#4403, c_tape_report.c): there the full expression is looked
    // at again at its end, and here the unit leaves for it (Tape.bail_reportable, where it is the first reason).
    const bool said = shifted && !chained && !questioned && !negated && !null && !cc->request->quiet;
#if BUSTER_TAPE_REPORT
    if (said)
    {
        tape_report_pending(cc, token, left, right);
    }
    else
#else
    cc->tape->bail_reportable |= said && cc->bail == NULL;
#endif
    if (chained || (!cc->request->quiet && (questioned || shifted || negated || null)))
    {
        tape_cc_bail(cc, null ? "an address compared with null (-Wtautological-pointer-compare)" :
                     "an operator's precedence clang questions (-Wparentheses, -Wshift-op-parentheses, -Wlogical-not-parentheses)");
    }
}

// A comparison of an operand with a constant its type's range doesn't hold, the constant converted as the comparison
// converts it (-Wtautological-constant-out-of-range-compare, quiet where it isn't evaluated), and of an object with itself
// (-Wtautological-compare: the same place, not a floating one) (#3820). The operands are the top two, not yet promoted.
static __attribute__((noinline, cold)) void tape_cc_compare_questioned(TapeCC* cc, uint32_t token, const TapeValue* other, const TapeValue* constant)
{
    uint32_t to = tape_cc_class(cc, other->type);
    if (to == TAPE_CLASS_BITFIELD)
    {
        to = tape_cc_class(cc, cc->types[other->type >> BUSTER_TAPE_TYPE_SHIFT].inner);
    }
    const uint32_t from = tape_cc_class(cc, constant->type);
    const uint32_t integers = BUSTER_TAPE_CLASSES_INTEGER & ~BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U64);
    if (tape_class_in(to, integers) && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER))
    {
        // The comparison's type: the promoted operands' usual conversion.
        const uint32_t a = tape_class_promote(to);
        const uint32_t b = tape_class_promote(from);
        const uint32_t wide = tape_class_sizes[a] > tape_class_sizes[b] ? a : (tape_class_sizes[b] > tape_class_sizes[a] ? b : 0u);
        const uint32_t common = wide != 0 ? (wide == TAPE_CLASS_I64 && (a == TAPE_CLASS_U64 || b == TAPE_CLASS_U64) ? TAPE_CLASS_U64 : wide)
                                          : (a == TAPE_CLASS_U32 || b == TAPE_CLASS_U32 ? TAPE_CLASS_U32 : (a == TAPE_CLASS_U64 || b == TAPE_CLASS_U64 ? TAPE_CLASS_U64 : a));
        const int64_t value = tape_imm_normalize(common, tape_imm_normalize(from, constant->imm));
        // The operand's values as the comparison's type has them: a signed one's in an unsigned comparison wrap to
        // two runs with a hole between, where a constant makes only == and != constant (clang's PromotedRange).
        const uint32_t bits = tape_class_sizes[common] * 8u;
        const uint64_t mask = bits == 64u ? UINT64_MAX : (UINT64_C(1) << bits) - 1u;
        const int64_t low = tape_class_low[to];
        const int64_t high = tape_class_high[to];
        bool out = false;
        if (!tape_class_in(common, BUSTER_TAPE_CLASSES_SIGNED))
        {
            const uint64_t v = (uint64_t)value & mask;
            const bool wraps = low < 0 && tape_class_sizes[to] < tape_class_sizes[common];
            const bool hole = v > (uint64_t)high && v < (((uint64_t)low) & mask);
            out = low >= 0 ? v > (uint64_t)high : (wraps && hole && (token == TAPE_EQ || token == TAPE_NE));
        }
        else
        {
            out = value < low || value > high;
        }
        if (out && to != TAPE_CLASS_I64 && tape_cc_evaluated(cc))
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_OUT_OF_RANGE_COMPARE, "a comparison with a constant the operand's type doesn't hold (-Wtautological-constant-out-of-range-compare)");
        }
    }
}

// An == whose left operand (below the right one on the stack, `left` its shape) is a modifiable object: no cast's value,
// nothing const. Its shape's bit, for -Wparentheses-equality (tape_expr_close_paren).
static inline uint32_t tape_cc_eq_object(const TapeCC* cc, uint32_t left)
{
    const TapeValue* const v = cc->vtop - 1;
    const uint32_t object = (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0) & ((left & BUSTER_TAPE_LAST_CAST) == 0) &
                            ((v->type & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) != BUSTER_TAPE_TYPE_CONST);
    return object * BUSTER_TAPE_LAST_EQ_OBJECT;
}

// A logical operator's constant right operand `b` (class `cls`, shape `shape`) other than 0 or 1, with an integer left
// operand that isn't _Bool (`left`: its class, and whether a macro's body wrote the operator): clang asks whether a
// bitwise operator was meant (-Wconstant-logical-operand), unless the operator came from a macro, or the operand has an
// effect (an assignment's value), which clang doesn't fold (#3820). (Wider than the full pipeline for an operator in a
// macro's argument, an enumerator beside it and a conditional's constant.)
static __attribute__((noinline, cold)) void tape_cc_logical_constant_check(TapeCC* cc, uint32_t left, const TapeValue* b, uint32_t cls, uint32_t shape)
{
    const uint32_t left_class = left & 0xffu;
    const uint32_t integers = BUSTER_TAPE_CLASSES_INTEGER & ~BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL);
    if ((left & BUSTER_TAPE_LOGICAL_MACRO) == 0 && (shape & BUSTER_TAPE_LAST_EFFECT) == 0 && (uint64_t)b->imm > 1u && tape_class_in(left_class, integers) && tape_class_in(cls, integers))
    {
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_CONSTANT_LOGICAL_OPERAND, "a logical operator's constant operand other than 0 or 1 (-Wconstant-logical-operand)");
    }
}

// A const object's read as a logical operator's right operand (#4730: `const int c = 5; return x && c;`): clang folds
// its initializer's value for -Wconstant-logical-operand. A symbol's value is read and checked as a constant's; a
// local's, which the path doesn't keep, leaves (wider: one of 0 or 1).
static __attribute__((noinline, cold)) void tape_cc_logical_const_object(TapeCC* cc, uint32_t left, const TapeValue* b, uint32_t shape)
{
    const uint32_t cls = tape_cc_class(cc, b->type);
    const uint32_t integers = BUSTER_TAPE_CLASSES_INTEGER & ~BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL);
    TapeValue known;
    if (tape_class_in(cls, integers) && tape_class_in(left & 0xffu, integers) && (left & BUSTER_TAPE_LOGICAL_MACRO) == 0 && (shape & BUSTER_TAPE_LAST_EFFECT) == 0)
    {
        if (b->kind != TAPE_VALUE_LOCAL && tape_cc_const_value(cc, b, cls, &known))
        {
            tape_cc_logical_constant_check(cc, left, &known, cls, shape);
        }
        else if (b->kind == TAPE_VALUE_LOCAL && (b->sym & BUSTER_TAPE_LOCAL_CONST_FOLDED) != 0)
        {
            tape_cc_bail_warning(cc, "a const local as a logical operator's operand, whose value clang folds (-Wconstant-logical-operand)");
        }
    }
}

// An == or != of `cast`, whose shape `shape` says it is a cast's from a float or a double to a wider floating type, with a
// constant `other` of the cast's type: clang compares the constant with the cast's operand's type, and one it doesn't
// hold exactly makes the comparison always false or always true (-Wliteral-range, #3820). (Wider: a constant that is no
// literal, `-0.1` or `0.1 * 2`, which clang doesn't look at.)
static __attribute__((noinline, cold)) void tape_cc_float_cast_compare(TapeCC* cc, const TapeValue* cast, const TapeValue* other, uint32_t shape)
{
    const uint32_t cls = tape_cc_class(cc, cast->type);
    if ((shape & (BUSTER_TAPE_LAST_FROM_FLOAT | BUSTER_TAPE_LAST_FROM_DOUBLE)) != 0 && other->kind == TAPE_VALUE_IMM && tape_cc_class(cc, other->type) == cls)
    {
        const long double constant = tape_cc_imm_long_double(cc, other, cls);
        const bool exact = (shape & BUSTER_TAPE_LAST_FROM_FLOAT) != 0 ? (long double)(float)constant == constant : (long double)(double)constant == constant;
        if (!exact)
        {
            tape_cc_bail_warning(cc, "a cast's floating value compared with a constant its operand's type can't hold (-Wliteral-range)");
        }
    }
}

// Whether the value `v` of shape `shape` is a truth, 1 or 0, as clang's isKnownToHaveBooleanValue has it (#3820): a
// comparison's, a logical operator's or a `!`'s value, as BUSTER_TAPE_LAST_TRUTH has it, or a _Bool (tape_cc_class's
// test, of a handle that isn't a pointer's). A macro without a branch: it runs at every comparison and bitwise
// operator, where a call or a branch would each count in the instrumented compile (#3817's G2).
#define BUSTER_TAPE_TRUTH(cc, shape, v)                                                                                  \
    ((uint32_t)(((shape) & BUSTER_TAPE_LAST_TRUTH) != 0) |                                                              \
     ((uint32_t)((cc)->type_classes[(v)->type >> BUSTER_TAPE_TYPE_SHIFT] == TAPE_CLASS_BOOL) & (uint32_t)(((v)->type & BUSTER_TAPE_TYPE_DEPTH) == 0)))

// The places of a constant a truth (0 or 1) is compared with, in the comparison's type: below 0, 0, 1 and above 1 (bits 0
// to 3), where each comparison with the truth on its left is decided whatever the truth is: < below 0, 0 and above 1;
// > below 0, 1 and above 1; == and != below 0 and above 1.
static const uint8_t tape_truth_decided[TAPE_NE - TAPE_LT + 1] = {
    [TAPE_LT - TAPE_LT] = 0xb, [TAPE_GT - TAPE_LT] = 0xd, [TAPE_LE - TAPE_LT] = 0xd, [TAPE_GE - TAPE_LT] = 0xb, [TAPE_EQ - TAPE_LT] = 0x9, [TAPE_NE - TAPE_LT] = 0x9,
};

// A truth compared with a constant that decides the comparison whichever it is (#3820), `constant_right` where the
// constant is the right operand: clang's -Wtautological-constant-out-of-range-compare for a constant neither 0 nor 1, and
// its -Wtautological-constant-compare for < 0, >= 0, <= 1 and > 1, where it is evaluated. A truth is a comparison's, a
// logical operator's, a `!`'s, as BUSTER_TAPE_LAST_TRUTH has it, or a _Bool. (Wider than clang for a 0 or a 1 that a
// macro or an enumerator wrote, which it lets be, and for a _Bool bit-field, which isn't looked at.)
static __attribute__((noinline, cold)) void tape_cc_truth_compare(TapeCC* cc, uint32_t token, const TapeValue* constant, bool constant_right)
{
    const uint32_t from = tape_cc_class(cc, constant->type);
    if (tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
    {
        // The constant as the comparison's type has it: its promoted type's (a truth is an int), as two halves.
        const uint32_t promoted = tape_class_promote(from);
        const bool wide = tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128);
        const bool is_signed = from == TAPE_CLASS_I128 || tape_class_in(promoted, BUSTER_TAPE_CLASSES_SIGNED);
        const int64_t value = tape_imm_normalize(promoted, constant->imm);
        uint64_t low = (uint64_t)value;
        uint64_t high = is_signed && value < 0 ? UINT64_MAX : 0u;
        if (wide)
        {
            tape_cc_wide_halves(cc, constant, &low, &high);
        }
        const bool negative = is_signed && (int64_t)high < 0;
        const bool small = high == 0 && low < 2u;
        const uint32_t place = negative ? 0u : (small ? (uint32_t)low + 1u : 3u);
        const uint32_t op = constant_right ? token : tape_token_swapped[token];
        if (((tape_truth_decided[op - TAPE_LT] >> place) & 1u) != 0 && tape_cc_evaluated(cc))
        {
            tape_cc_bail_warning(cc, small ? "a truth compared with 0 or 1 so that the comparison is decided (-Wtautological-constant-compare)"
                                           : "a truth compared with a constant other than 0 or 1 (-Wtautological-constant-out-of-range-compare)");
        }
    }
}

// A comparison's or a shift's operands, the top two values, not yet decayed (#3820): an object compared with itself, a
// truth compared with a constant (tape_cc_truth_compare), and a shift of the constant 0. Only those operators come here,
// by one bit of a table (tape_cc_reduce); a comparison with a constant its type doesn't hold is looked at in
// tape_cc_binary's path for it. What this returns is the result's shape beside its operator's: a shift of 0 is a truth
// clang knows, and an == of a modifiable object is -Wparentheses-equality's.
static inline uint32_t tape_cc_operands_check(TapeCC* cc, uint32_t token, uint32_t left, uint32_t right)
{
    const TapeValue* const a = cc->vtop - 1;
    const TapeValue* const b = cc->vtop;
    uint32_t shape = 0;
    // A truth beside exactly one constant, read without a branch: `constants` has bit 0 for the left operand's and bit
    // 1 for the right one's, and the other operand is the top value but where the constant is the right operand.
    const uint32_t constants = (uint32_t)(a->kind == TAPE_VALUE_IMM) | ((uint32_t)(b->kind == TAPE_VALUE_IMM) << 1);
    const uint32_t constant_right = constants >> 1;
    const TapeValue* const other = cc->vtop - constant_right;
    const uint32_t other_shape = right ^ ((left ^ right) & (0u - constant_right));
    const uint32_t truth_beside_one = (uint32_t)(constants - 1u < 2u) & BUSTER_TAPE_TRUTH(cc, other_shape, other);
    if (__builtin_expect(token == TAPE_SHL, 0))
    {
        // (A shift of 0, or of a constant by a constant, as a truth is one clang knows: -Wtautological-constant-compare.)
        shape = (uint32_t)((a->kind == TAPE_VALUE_IMM) & ((a->imm == 0) | (b->kind == TAPE_VALUE_IMM))) * BUSTER_TAPE_LAST_CONSTANT_TRUTH;
    }
    else if (__builtin_expect(truth_beside_one != 0, 0))
    {
        tape_cc_truth_compare(cc, token, cc->vtop - (constant_right ^ 1u), constant_right != 0);
    }
    else if (__builtin_expect(a->kind == b->kind && ((BUSTER_TAPE_KINDS_MEMORY >> a->kind) & 1u) != 0 && a->disp == b->disp && a->sym == b->sym &&
                              (a->reg == b->reg || (a->kind == TAPE_VALUE_IND && a->sym != 0)) && a->index == b->index && a->type == b->type &&
                              (a->kind != TAPE_VALUE_IND || (a->sym != 0 && a->index == 0)), 0) &&
             !tape_class_in(tape_cc_class(cc, a->type), BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128)) &&
             ((left | right) & BUSTER_TAPE_LAST_CAST) == 0)
    {
        // (An operand a cast made is another expression to clang, even where the cast ends at the object's type.)
        tape_cc_bail_warning(cc, "a comparison of an object with itself (-Wtautological-compare)");
    }
    // Two arrays compared, as objects rather than their addresses: clang's array comparison (#4331), whatever their
    // identity. A string literal's is -Wstring-compare's, and the operands are the top two values, not yet decayed.
    if (__builtin_expect(tape_cc_class(cc, a->type) == TAPE_CLASS_ARRAY && tape_cc_class(cc, b->type) == TAPE_CLASS_ARRAY, 0) &&
        !tape_cc_string_address(cc, a) && !tape_cc_string_address(cc, b))
    {
        tape_cc_bail_warning(cc, "a comparison of two arrays (-Wtautological-compare)");
    }
    if (__builtin_expect(((left | right) & (BUSTER_TAPE_LAST_FROM_FLOAT | BUSTER_TAPE_LAST_FROM_DOUBLE)) != 0, 0) && (token == TAPE_EQ || token == TAPE_NE))
    {
        tape_cc_float_cast_compare(cc, a, b, left);
        tape_cc_float_cast_compare(cc, b, a, right);
    }
    if ((token == TAPE_EQ || token == TAPE_NE) && ((left | right) & BUSTER_TAPE_LAST_NULL_CHAR) != 0)
    {
        const TapeValue* other = (left & BUSTER_TAPE_LAST_NULL_CHAR) != 0 ? b : a;
        const uint32_t cls = tape_cc_class(cc, other->type);
        if (cls == TAPE_CLASS_PTR || cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_FUNCTION)
        {
            tape_cc_bail_warning(cc, "comparing a pointer with a null character constant");
        }
    }
    return shape | (token == TAPE_EQ ? tape_cc_eq_object(cc, left) : 0u);
}


// The memory functions whose length clang compares with their pointers' (CheckMemaccessArguments): the name, the
// length's argument and the pointers' (a bit each, from the first), #3820.
typedef struct TapeMemaccess TapeMemaccess;
struct TapeMemaccess
{
    const char* name;
    uint8_t length;
    uint8_t pointers;
};

static const TapeMemaccess tape_memaccess[] = {
    { "memset", 3, 1 }, { "memcpy", 3, 3 }, { "memmove", 3, 3 }, { "memcmp", 3, 3 }, { "bcmp", 3, 3 }, { "mempcpy", 3, 3 },
    { "strncmp", 3, 3 }, { "strncasecmp", 3, 3 }, { "strncpy", 3, 3 }, { "strncat", 3, 3 }, { "bzero", 2, 1 }, { "bcopy", 3, 3 },
    { "strndup", 2, 1 },
};

// sizeof of a pointer object `v` (#3820): as a call's whole length argument, of a memory function whose pointer argument
// is the same object, clang asks whether the pointee's size was meant (-Wsizeof-pointer-memaccess). The arguments
// before it wait unevaluated on the value stack, below the call's frame. (Wider than clang where the sizeof is only
// part of the length.)
static __attribute__((noinline, cold)) void tape_cc_sizeof_pointer(TapeCC* cc, const TapeValue* v)
{
    const TapeOp* op = cc->otop;
    while (op > cc->ops && op->kind != TAPE_OP_CALL && op->kind != TAPE_OP_BASE)
    {
        op -= 1;
    }
    const TapeValue* const callee = cc->values + op->a;
    // (A library builtin's callee is its function's, whose symbol has its name, #4253: without a branch, as the
    // compile's count holds this check's to its own.)
    const bool library = ((uint32_t)(callee->kind == TAPE_VALUE_BUILTIN) & (uint32_t)((uint32_t)callee->imm >= TAPE_BUILTIN_LIBRARY)) != 0;
    if (op->kind == TAPE_OP_CALL && ((uint32_t)(callee->kind == TAPE_VALUE_GLOBAL) | (uint32_t)library) != 0 && v > callee)
    {
        const uint32_t position = (uint32_t)(v - callee);
        const TapeObjSym* const symbol = cc->compiled->syms + (library ? (uint32_t)callee->imm - TAPE_BUILTIN_LIBRARY : callee->sym);
        const uint32_t ident = symbol->ident;
        // (A library builtin's symbol has its name in the names, or, declared before, its identifier spells it.)
        const char* const spelled = library && symbol->name != 0 ? (const char*)cc->compiled->names + symbol->name : ident != 0 ? tape_ident_text(cc->tape->names, ident) : "";
        // (`__builtin_memcpy` is memcpy's, #4729.)
        const char* const name = strncmp(spelled, "__builtin_", 10) == 0 ? spelled + 10 : spelled;
        // The same pointer: the same object or address (`&s`), or a global's read through the GOT by its symbol (`IND`
        // keeps it, #4729). A member or a dereference read through a register (`s->p`, `*a`) is no object the path can
        // tell from another of its type (RAD Debugger copies `x->p` by `sizeof(y->p)`, which clang compares as
        // expressions and keeps quiet): a gap.
        bool same = false;
        for (uint32_t i = 0; i < sizeof(tape_memaccess) / sizeof(tape_memaccess[0]); i += 1)
        {
            const TapeMemaccess* const f = tape_memaccess + i;
            for (uint32_t k = 1; f->length == position && strcmp(f->name, name) == 0 && k < position; k += 1)
            {
                const TapeValue* const arg = callee + k;
                const bool object = arg->kind == v->kind && (arg->reg == v->reg || (v->kind == TAPE_VALUE_IND && v->sym != 0)) && arg->disp == v->disp && arg->sym == v->sym &&
                                    arg->index == v->index;
                same |= ((f->pointers >> (k - 1u)) & 1u) != 0 && object;
            }
        }
        // (Clang gives this warning by the name under -fno-builtin too (#4251, measured): the name alone decides.)
        if (same)
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_SIZEOF_POINTER_MEMACCESS, "sizeof of a memory function's pointer as its length (-Wsizeof-pointer-memaccess)");
        }
    }
}

// A sizeof that is a memory call's fill (#4744): at the sizeof the arguments before it wait on the value
// stack, as tape_cc_sizeof_pointer reads them. A memset fill of a sizeof leaves (wider than clang where a
// cast or a sum follows it, as that check is); a pointer type as a length is tape_cc_sizeof_pointer's.
static __attribute__((noinline, cold)) void tape_cc_sizeof_memory_shape(TapeCC* cc, const TapeValue* v, uint32_t sized_type)
{
    const TapeOp* op = cc->otop;
    while (op > cc->ops && op->kind != TAPE_OP_CALL && op->kind != TAPE_OP_BASE)
    {
        op -= 1;
    }
    const TapeValue* const callee = op->kind == TAPE_OP_CALL ? cc->values + op->a : cc->values;
    const bool library = op->kind == TAPE_OP_CALL && callee->kind == TAPE_VALUE_BUILTIN && (uint32_t)callee->imm >= TAPE_BUILTIN_LIBRARY;
    const bool inside = op->kind == TAPE_OP_CALL && v > callee && (callee->kind == TAPE_VALUE_GLOBAL || library);
    const uint32_t position = (uint32_t)(v - callee);
    const TapeObjSym* const symbol = inside ? cc->compiled->syms + (library ? (uint32_t)callee->imm - TAPE_BUILTIN_LIBRARY : callee->sym) : cc->compiled->syms;
    const uint32_t ident = inside ? symbol->ident : 0;
    const char* const spelled = inside && library && symbol->name != 0 ? (const char*)cc->compiled->names + symbol->name : ident != 0 ? tape_ident_text(cc->tape->names, ident) : "";
    const char* const name = strncmp(spelled, "__builtin_", 10) == 0 ? spelled + 10 : spelled;
    // The sizeof result is the argument itself only where the next executed op does not consume it into a
    // larger expression: inside another argument's subexpression (an index, a sum) it sits at the fill's
    // stack place without being the fill.
    const uint8_t next = cc->otop->kind;
    const bool direct = next == TAPE_OP_CALL || next == TAPE_OP_BASE || next == TAPE_OP_PAREN;
    if (inside && direct && strcmp(name, "memset") == 0 && position == 2u)
    {
        tape_cc_bail_warning(cc, "a memset whose fill is a sizeof expression (-Wmemset-transposed-args)");
    }
    // A pointer type as the length (#4744): clang's -Wsizeof-pointer-memaccess when the destination (or, for
    // memcpy/memmove, the source) has that very pointer type to a record, and the sizeof is the argument
    // itself: the token after it closes the argument, where a following operator (a product's `*` is not yet
    // an op here) or a cast makes it a larger expression clang does not warn of.
    if (inside && direct && sized_type != 0 && tape_cc_class(cc, sized_type) == TAPE_CLASS_PTR && position == 3u &&
        tape_cc_class(cc, tape_cc_pointee(cc, sized_type)) == TAPE_CLASS_RECORD &&
        (strcmp(name, "memset") == 0 || strcmp(name, "memcpy") == 0 || strcmp(name, "memmove") == 0) &&
        (tape_cc_peek(cc, 0) == TAPE_RPAREN || tape_cc_peek(cc, 0) == TAPE_COMMA) &&
        ((callee + 1)->type == sized_type ||
         ((strcmp(name, "memcpy") == 0 || strcmp(name, "memmove") == 0) && (callee + 2)->type == sized_type)))
    {
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_SIZEOF_POINTER_MEMACCESS,
                           "sizeof of a memory function's pointer as its length (-Wsizeof-pointer-memaccess)");
    }
}

// A bare sizeof of a named array can be divided by another sizeof of the same element size.
// Only the pointer rule compares types. The denominator's value already supplies its size.
static __attribute__((noinline, cold)) void tape_cc_sizeof_division(TapeCC* cc, uint32_t object, uint32_t divisor, uint64_t size)
{
    const uint32_t element = tape_cc_pointee(cc, object);
    if (tape_cc_class(cc, object) == TAPE_CLASS_ARRAY)
    {
        const uint64_t element_size = tape_cc_size(cc, element);
        if (element_size > 1u && element_size != size)
        {
            tape_cc_bail_warning(cc, "a sizeof division using the wrong array element size (-Wsizeof-array-div)");
        }
    }
    else if (tape_cc_types_compatible(cc, tape_cc_unqualified(element), tape_cc_unqualified(divisor)))
    {
        tape_cc_bail_warning(cc, "a pointer size divided by its pointee's size (-Wsizeof-pointer-div)");
    }
}

// `&` of a packed record's member whose type wants more alignment than packing gives (tape_cc_member_packed, #4109):
// clang's -Waddress-of-packed-member, unless the address is converted at once to an integer, or to a pointer to bytes,
// to void or to another type of alignment 1. Where the member is a record, an array or a pointer, the unit leaves. A
// scalar's address is a pointer to its packed view (tape_cc_packed_view), which no pointer of another type is
// compatible with, so that its conversion to one leaves; its shape (BUSTER_TAPE_LAST_PACKED) makes an operator but such
// a cast leave (tape_cc_packed_operand). Under -w no record is looked at (TapeCC.packed_records).
static __attribute__((noinline, cold)) uint32_t tape_cc_address_packed(TapeCC* cc, TapeValue* v)
{
    const uint32_t cls = tape_cc_class(cc, v->type);
    if ((v->type & BUSTER_TAPE_TYPE_DEPTH) != 0 || cls == TAPE_CLASS_RECORD || cls == TAPE_CLASS_ARRAY)
    {
        tape_cc_bail_warning(cc, "the address of a packed record's member that is a record, an array or a pointer (-Waddress-of-packed-member)");
    }
    else
    {
        v->type = tape_cc_packed_view_of(cc, v->type);
    }
    cc->misaligned = (TapeValue){ .kind = TAPE_VALUE_NONE };
    return BUSTER_TAPE_LAST_PACKED;
}

// An operand that is a packed record's member's address (BUSTER_TAPE_LAST_PACKED, #4109): clang's
// -Waddress-of-packed-member, but for a cast to `to` that is an integer's, or a pointer to a type that is incomplete
// (void) or of alignment 1 (`to` is 0 for any other operator).
static __attribute__((noinline, cold)) void tape_cc_packed_operand(TapeCC* cc, uint32_t to)
{
    const uint32_t cls = to != 0 ? tape_cc_class(cc, to) : TAPE_CLASS_VOID;
    const uint32_t pointee = cls == TAPE_CLASS_PTR ? tape_cc_pointee(cc, to) : 0u;
    const bool discarded = tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) ||
                           (cls == TAPE_CLASS_PTR && (!tape_cc_type_complete(cc, pointee) || tape_cc_class(cc, pointee) == TAPE_CLASS_FUNCTION || tape_cc_align(cc, pointee) <= 1u));
    if (!discarded)
    {
        tape_cc_bail_warning(cc, "the address of a packed record's member as an operand (-Waddress-of-packed-member)");
    }
}

// Whether __alignof__'s operand, at the current token, is a name alone, `x` or `(x)`, and no expression of one: a
// postfix operator after it makes another (`(x)[0]` is `((x)[0])`), whose alignment clang takes from its type.
static __attribute__((noinline, cold)) uint32_t tape_cc_alignof_plain(TapeCC* cc)
{
    const uint32_t parenthesized = (uint32_t)(tape_cc_peek(cc, 0) == TAPE_LPAREN);
    const uint32_t after = tape_cc_peek(cc, 1u + 2u * parenthesized);
    const bool named = tape_cc_peek(cc, parenthesized) == TAPE_IDENT && (parenthesized == 0 || tape_cc_peek(cc, 2) == TAPE_RPAREN);
    const bool postfix = after == TAPE_LBRACKET || after == TAPE_LPAREN || after == TAPE_DOT || after == TAPE_ARROW || after == TAPE_INC || after == TAPE_DEC;
    return (uint32_t)(named && !postfix);
}

// __alignof__ of an object once the unit declared an alignment (#4252: x86_target_forms.c's tables, aligned(64), which
// static assertions ask of): clang's is its declaration's. The path keeps a file-scope array's, the largest any of its
// declarations asked or its type's (TapeObjSym.align, BUSTER_TAPE_SYM_ARRAY_ALIGN): where that is above its type's, a
// declaration asked it, and it is clang's. Anything else leaves: an operand but a name alone (`plain`,
// tape_cc_alignof_plain), an alignment asked below the type's alone (clang's is the asked one), another object.
static __attribute__((noinline, cold)) uint32_t tape_cc_alignof_declared(TapeCC* cc, const TapeValue* v, uint32_t plain)
{
    uint32_t declared = 0;
    if (plain != 0 && v->kind == TAPE_VALUE_GLOBAL && v->disp == 0 && tape_cc_class(cc, v->type) == TAPE_CLASS_ARRAY)
    {
        const TapeObjSym* const symbol = cc->compiled->syms + v->sym;
        const uint32_t natural = tape_cc_align(cc, v->type);
        declared = (symbol->extra_flags & BUSTER_TAPE_SYM_ARRAY_ALIGN) != 0 && symbol->align > natural ? symbol->align : 0u;
    }
    if (declared == 0)
    {
        tape_cc_bail(cc, "__alignof__ of an object, whose declaration clang reads");
    }
    return declared;
}

// Out-of-line slow reductions (CAST, ANDAND, OROR, TERNARY, SIZEOF) so hot BINARY/ASSIGN/UNARY stay compact (#3743).
static __attribute__((noinline, cold)) void tape_cc_reduce_slow(TapeCC* cc, TapeOp op, uint32_t before)
{
    switch (op.kind)
    {
        case TAPE_OP_PART:
            // __real__ or __imag__ (#4252; op.a: which), a complex operand's part: a unary operator of its own kind, so
            // that the unary switch of every other one keeps its cases (a case of its keyword's token there cost
            // sqlite3.c's plain -c about 40,000 instructions).
            if (__builtin_expect((before & BUSTER_TAPE_LAST_PACKED) != 0, 0))
            {
                tape_cc_packed_operand(cc, 0);
            }
            tape_cc_complex_part(cc, cc->vtop, op.a != 0);
            cc->last = 0;
            break;
        case TAPE_OP_CAST:
        {
            TapeValue* const v = cc->vtop;
            const uint32_t to = tape_cc_class(cc, op.a);
            if (__builtin_expect((before & BUSTER_TAPE_LAST_PACKED) != 0, 0))
            {
                tape_cc_packed_operand(cc, to == TAPE_CLASS_VOID ? 0u : op.a);
            }
            if (to == TAPE_CLASS_VOID)
            {
                // (A builtin function's name not called is clang's error, #3820, and so is an object of a record
                // type that isn't complete, `(void)*p`, #4720.)
                if (__builtin_expect(v->kind == TAPE_VALUE_BUILTIN, 0))
                {
                    tape_cc_bail(cc, "a builtin function that isn't called");
                }
                else if (__builtin_expect(tape_cc_class(cc, v->type) == TAPE_CLASS_RECORD, 0) && !tape_cc_type_complete(cc, v->type))
                {
                    tape_cc_bail(cc, "a value of an incomplete type");
                }
                // `(void)*p` of a void pointer: an object of type void, clang's -Wvoid-ptr-dereference (#4730; `*p;` leaves
                // as an unused value).
                else if (__builtin_expect(((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0 && tape_cc_class(cc, v->type) == TAPE_CLASS_VOID, 0))
                {
                    tape_cc_bail_warning(cc, "an object of type void, a void pointer's dereference (-Wvoid-ptr-dereference)");
                }
                tape_cc_discard(cc, v);
                v->kind = TAPE_VALUE_VOID;
                v->type = op.a;
                v->flags = 0;
                // (A noreturn call's mark stays: `(void)g();` ends what follows it as `g();` does.)
                cc->last = BUSTER_TAPE_LAST_EFFECT | (before & BUSTER_TAPE_LAST_NORETURN);
            }
            else
            {
                // A stack address cast to an integer as wide keeps no kind: a return whose value is a cast reads its mark
                // (`return (long)&x;`, `return (int *)(long)&x;`, #4730; `(long)&x + 1` is quiet in clang, and here).
                if (__builtin_expect(tape_cc_stack_arm(cc, v) && (to == TAPE_CLASS_I64 || to == TAPE_CLASS_U64), 0))
                {
                    cc->stack_cast = true;
                }
                const uint32_t from = tape_cc_decay(cc, v);
                // (A pointer cast in an array's size the engine reads makes no integer constant expression, #4714:
                // tape_cc_const_resolve.)
                cc->const_pointer_cast |= (uint8_t)(cc->const_ice != 0 && cc->unevaluated == 0 && to == TAPE_CLASS_PTR);
                // A pointer cast to an integer narrower than itself, but _Bool: clang's -Wpointer-to-int-cast (#3820).
                if (__builtin_expect(from == TAPE_CLASS_PTR, 0) && to != TAPE_CLASS_BOOL && tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER) && tape_class_sizes[to] < 8u)
                {
                    tape_cc_bail_warning(cc, "a pointer cast to a smaller integer (-Wpointer-to-int-cast)");
                }
                // An integer narrower than a pointer, but _Bool, cast to one, unless it is a constant: clang's
                // -Wint-to-pointer-cast (#4333; wider: an enumeration's value, which clang lets be).
                if (__builtin_expect(to == TAPE_CLASS_PTR, 0) && from != TAPE_CLASS_BOOL && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) && tape_class_sizes[from] < 8u &&
                    v->kind != TAPE_VALUE_IMM)
                {
                    tape_cc_bail_warning(cc, "an integer cast to a pointer wider than it (-Wint-to-pointer-cast)");
                }
#if BUSTER_TAPE_WALL
                if (to == TAPE_CLASS_RECORD && from == TAPE_CLASS_RECORD)
                {
                    // (-Wpedantic's "C99 forbids casting nonscalar type to the same type", #4648: wider, a vector's too.)
                    BUSTER_TAPE_WALL_PEDANTIC(cc, "a cast of a record to its own type (-Wpedantic)");
                }
#endif
                // (A _BitInt is its class alone, in no set: tape_cc_convert_bitint makes its casts, #4252.)
                if (!tape_class_in(to, BUSTER_TAPE_CLASSES_TRUTH | BUSTER_TAPE_CLASSES_WIDE128) && to != TAPE_CLASS_BITINT && !(to == TAPE_CLASS_RECORD && from == TAPE_CLASS_RECORD))
                {
                    tape_cc_bail(cc, "a cast to a type that isn't scalar");
                }
                else if (to == TAPE_CLASS_RECORD && !tape_cc_record_copy_compatible(cc, v->type, op.a))
                {
                    // A record's cast to another record type, or to an incomplete one: clang's error (#4720). (Wider:
                    // GNU's cast to a union of a member's record type leaves too.)
                    tape_cc_bail(cc, "a cast between different record types");
                }
                else if (to != TAPE_CLASS_RECORD || !tape_cc_vector_cast(cc, v, op.a))
                {
                    // A pointer retyped to a wider or more aligned pointee may hide its object's width or alignment
                    // (`(long *)&i`, #4377): an atomic builtin reaching it counts as underaligned since its name
                    // (tape_cc_atomic_operand).
                    cc->underaligned_members += (uint32_t)(from == TAPE_CLASS_PTR && to == TAPE_CLASS_PTR && tape_cc_widens_pointee(cc, v->type, op.a) &&
                                                           tape_cc_builtin_object_argument(cc, v));
                    tape_cc_convert(cc, v, from, op.a);
                    // (A cast's value isn't its operand's literal, for -Wstring-plus-char: #4729.)
                    if (__builtin_expect(v->kind == TAPE_VALUE_IMM && (v->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
                    {
                        v->flags &= (uint8_t)~BUSTER_TAPE_VALUE_CHAR;
                    }
                    // A cast to the type a value has already leaves it in memory, but no object (`&(int)i`,
                    // `(int)i = 1`, #3820): marked without a branch.
                    v->flags |= (uint8_t)(((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) * BUSTER_TAPE_VALUE_TEMPORARY);
                }
                // (A float's or a double's value made a wider floating type's: the shape says which, #3820.)
                const uint32_t wider = (uint32_t)(to == TAPE_CLASS_F64) | (uint32_t)(to == TAPE_CLASS_F80);
                cc->last = BUSTER_TAPE_LAST_CAST | ((uint32_t)(from == TAPE_CLASS_F32) & wider) * BUSTER_TAPE_LAST_FROM_FLOAT |
                           ((uint32_t)(from == TAPE_CLASS_F64) & (uint32_t)(to == TAPE_CLASS_F80)) * BUSTER_TAPE_LAST_FROM_DOUBLE;
                // A null cast to plain char is a null character constant to compare (#4744).
                if ((op.a >> BUSTER_TAPE_TYPE_SHIFT) == TAPE_BASIC_CHAR && (op.a & BUSTER_TAPE_TYPE_DEPTH) == 0 && v->kind == TAPE_VALUE_IMM && v->imm == 0)
                {
                    cc->last |= BUSTER_TAPE_LAST_NULL_CHAR;
                }
            }
            break;
        }
        case TAPE_OP_ANDAND:
        case TAPE_OP_OROR:
        {
            TapeValue* const b = cc->vtop;
            if (__builtin_expect((before & BUSTER_TAPE_LAST_PACKED) != 0, 0))
            {
                tape_cc_packed_operand(cc, 0);
            }
            BUSTER_TAPE_WALL_TRUTH(cc, before);
            if (__builtin_expect(BUSTER_TAPE_CONST_READ(b), 0))
            {
                tape_cc_logical_const_object(cc, op.c, b, before);
            }
            const uint32_t cls = tape_cc_decay_truth(cc, b);
            const bool is_and = op.kind == TAPE_OP_ANDAND;
            if (__builtin_expect(b->kind == TAPE_VALUE_IMM, 0))
            {
                tape_cc_logical_constant_check(cc, op.c, b, cls, before);
            }
            // (`&x` as the right operand is a truth: its mark stays for tape_cc_to_flags.)
            // (A warn_unused_result call's mark, either operand's: the value discarded is clang's -Wunused-value, #4728.)
            cc->last = ((before | op.b) & (BUSTER_TAPE_LAST_EFFECT | BUSTER_TAPE_LAST_MUST_USE)) | BUSTER_TAPE_LAST_TRUTH | (before & BUSTER_TAPE_LAST_ADDRESS);
            if ((op.flags & BUSTER_TAPE_OP_CONSTANT) != 0 && ((op.flags & BUSTER_TAPE_OP_TRUE) != 0) != is_and)
            {
                // 0 && b, 1 || b: the right operand's code isn't kept. It is a scalar all the same (`1 || s` is
                // clang's error, #4720); clang still reads a constant truth of it (#4727: `0 && 1 << 40`).
                if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
                {
                    tape_cc_bail(cc, "a logical operator on a value that isn't scalar");
                }
                if (__builtin_expect((before & BUSTER_TAPE_LAST_CONSTANT_TRUTH) != 0, 0))
                {
                    tape_cc_bail_warning(cc, "a truth clang knows: an address, a conditional of nonzero constants, a shift of constants");
                }
                if (__builtin_expect(cc->const_ice != 0, 0))
                {
                    tape_cc_const_skipped(cc, b);
                }
                tape_cc_discard(cc, b);
                tape_cc_dead_leave(cc);
                *b = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = !is_and };
            }
            else if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
            {
                tape_cc_bail(cc, "a logical operator on a value that isn't scalar");
            }
            else if ((op.flags & BUSTER_TAPE_OP_CONSTANT) != 0)
            {
                // 1 && b, 0 || b: b's truth.
                if (b->kind == TAPE_VALUE_IMM)
                {
                    b->imm = tape_cc_imm_truth(cc, b, cls);
                    b->type = BUSTER_TAPE_T_INT;
                }
                else
                {
                    tape_cc_to_flags(cc, b, cls);
                }
            }
            else
            {
                tape_cc_to_flags(cc, b, cls);
                if (is_and)
                {
                    b->false_list = tape_cc_join_chains(cc, op.a, b->false_list);
                }
                else
                {
                    b->true_list = tape_cc_join_chains(cc, op.a, b->true_list);
                }
            }
            break;
        }
        case TAPE_OP_TERNARY:
        {
            // (A conditional whose second arm is the value after the last product, a sum's right operand, takes that
            // product too: no fusion takes it, tape_cc_reduce.)
            cc->fma_slot |= 0u - (uint32_t)((uint32_t)(cc->vtop - cc->values) == cc->fma_slot + 1u);
            if (__builtin_expect((before & BUSTER_TAPE_LAST_PACKED) != 0, 0))
            {
                tape_cc_packed_operand(cc, 0);
            }
            // (Both arms nonzero integer constants: a truth clang knows, #3820.)
            const uint32_t second = (cc->vtop->kind == TAPE_VALUE_IMM) & (cc->vtop->imm != 0) & tape_class_in(tape_cc_class(cc, cc->vtop->type), BUSTER_TAPE_CLASSES_INTEGER);
            const uint32_t first = (op.flags & BUSTER_TAPE_OP_CONSTANT) != 0
                                       ? ((op.flags & BUSTER_TAPE_OP_TRUE) != 0 ? 0u : (op.c >> 9) & 1u)
                                       : (uint32_t)((op.flags & (BUSTER_TAPE_OP_IMM_ARM | BUSTER_TAPE_OP_NULL_ARM)) == BUSTER_TAPE_OP_IMM_ARM);
            uint32_t known = first & second;
            // (Both arms truths: a truth, as clang's isKnownToHaveBooleanValue has it.)
            const uint32_t truth = (op.c >> 17) & BUSTER_TAPE_TRUTH(cc, before, cc->vtop);
            // (An arm whose truth clang knows makes the value's known too: clang reads each arm's, #4730.)
            known |= ((op.c >> 18) & 1u) | (uint32_t)((before & BUSTER_TAPE_LAST_CONSTANT_TRUTH) != 0);
            // (Either arm's warn_unused_result call marks the value: discarded, clang's -Wunused-result or -Wunused-value, #4728.)
            cc->last = ((before | (op.c >> 16)) & BUSTER_TAPE_LAST_EFFECT) | known * BUSTER_TAPE_LAST_CONSTANT_TRUTH | truth * BUSTER_TAPE_LAST_TRUTH | BUSTER_TAPE_LAST_MADE |
                       ((before & BUSTER_TAPE_LAST_WALL_SHIFT) | ((op.c >> 21) & 1u) * BUSTER_TAPE_LAST_WALL_SHIFT) |
                       ((before & BUSTER_TAPE_LAST_MUST_USE) | ((op.c >> 20) & 1u) * BUSTER_TAPE_LAST_MUST_USE);
            if ((op.flags & BUSTER_TAPE_OP_ELSE) == 0)
            {
                tape_cc_bail(cc, "a conditional without its colon");
            }
            else if ((op.flags & BUSTER_TAPE_OP_CONSTANT) != 0)
            {
                // The arm the constant condition chooses is the value, converted to the type both arms make.
                uint32_t other_type = op.b;
                uint32_t other_class = op.c & 0xffu;
                bool other_null = (op.c & 0x100u) != 0;
                // (A skipped first arm's fraction, kept at the colon in bit 19.)
                cc->last |= ((op.c >> 19) & 1u) * BUSTER_TAPE_LAST_SKIPPED_FRACTION;
                if ((op.flags & BUSTER_TAPE_OP_TRUE) != 0)
                {
                    // The first arm is the value; the second's code isn't kept.
                    TapeValue* const y = cc->vtop;
                    other_class = tape_cc_decay(cc, y);
                    other_type = y->type;
                    other_null = y->kind == TAPE_VALUE_IMM && y->imm == 0;
                    if (__builtin_expect(y->kind == TAPE_VALUE_IMM, 0) && tape_cc_skipped_width_arm(cc, y, before))
                    {
                        tape_cc_bail_warning(cc, "a constant conditional's skipped arm as wide as a narrower signed type (-Wconstant-conversion)");
                    }
                    known = second & (y[-1].kind == TAPE_VALUE_IMM) & (y[-1].imm != 0) & tape_class_in(tape_cc_class(cc, y[-1].type), BUSTER_TAPE_CLASSES_INTEGER);
                    cc->last |= known * BUSTER_TAPE_LAST_CONSTANT_TRUTH | (uint32_t)tape_cc_fraction_arm(cc, y, tape_cc_class(cc, y->type)) * BUSTER_TAPE_LAST_SKIPPED_FRACTION;
                    if (__builtin_expect(cc->const_ice != 0, 0))
                    {
                        tape_cc_const_skipped(cc, y);
                    }
                    tape_cc_discard(cc, y);
                    cc->vtop -= 1;
                    tape_cc_dead_leave(cc);
                }
                tape_cc_conditional_constant(cc, cc->vtop, other_type, other_class, other_null);
                if (__builtin_expect(cc->vtop->kind == TAPE_VALUE_IMM && (cc->vtop->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
                {
                    cc->vtop->flags &= (uint8_t)~BUSTER_TAPE_VALUE_CHAR;
                }
            }
            else
            {
                TapeValue* const x = cc->vtop - 1;
                TapeValue* const y = cc->vtop;
                const uint32_t xr = op.c & 0xffu;
                if (__builtin_expect(tape_cc_stack_arm(cc, y), 0))
                {
                    cc->stack_arm = true;
                }
                const uint32_t cx = (op.c >> 8) & 0xffu;
                const uint32_t x_type = x->type;
                // (A literal second arm after another first one rides the first's flag from here, #4725.)
                const bool literal_first = (op.flags & BUSTER_TAPE_OP_LITERAL_ARM) != 0;
                if (literal_first || __builtin_expect(y->kind == TAPE_VALUE_GLOBAL && y->sym == cc->compiled->section_syms[TAPE_SECTION_STRINGS], 0))
                {
                    tape_cc_format_arms(cc, y, literal_first);
                    op.flags |= BUSTER_TAPE_OP_LITERAL_ARM;
                }
                uint32_t cy = tape_cc_decay(cc, y);
                // Both arms' constants, summarized for the result's conversions (#3820).
                uint32_t arms = op.c >> 24;
                if (__builtin_expect(BUSTER_TAPE_CONVERSION_SUSPECT(y, cy, TAPE_CLASS_VOID, 0u), 0))
                {
                    arms = tape_arms_merge(arms, tape_cc_arm_summary(cc, y, cy));
                }
                if (cx == TAPE_CLASS_VOID || cy == TAPE_CLASS_VOID)
                {
                    tape_cc_discard(cc, y);
                    tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                    *x = (TapeValue){ .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
                }
                else if (tape_class_in(cx, BUSTER_TAPE_CLASSES_COMPLEX) || tape_class_in(cy, BUSTER_TAPE_CLASSES_COMPLEX))
                {
                    const uint32_t all_arith = BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX;
                    if (!tape_class_in(cx, BUSTER_TAPE_CLASSES_COMPLEX) || !tape_class_in(cy, all_arith) || tape_complex_common_class(cx, cy) != cx)
                    {
                        tape_cc_bail(cc, "a conditional whose second arm widens to a complex type");
                    }
                    else
                    {
                        if (y->kind == TAPE_VALUE_FLAGS)
                        {
                            tape_cc_flags_to_reg(cc, y);
                        }
                        if (cy != cx)
                        {
                            tape_cc_convert(cc, y, cy, x_type);
                        }
                        tape_cc_address(cc, y);
                        tape_cc_load_into(cc, y, TAPE_CLASS_PTR, TAPE_CLASS_PTR, xr);
                        cc->gp_free &= ~(1u << xr);
                    }
                    tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                    *x = (TapeValue){ .type = x_type, .kind = TAPE_VALUE_IND, .reg = (uint8_t)xr };
                }
                else if (cx == TAPE_CLASS_F80 || cy == TAPE_CLASS_F80)
                {
                    // A long double result: each arm an object, the second's address into the register the first's
                    // is in. (A first arm of another arithmetic type is converted on its own path,
                    // tape_cc_arm_join_widened.)
                    const bool widened = cx != TAPE_CLASS_F80 && cy == TAPE_CLASS_F80 && tape_class_in(cx, BUSTER_TAPE_CLASSES_ARITHMETIC);
                    if (widened)
                    {
                        tape_cc_arm_join_widened(cc, x, y, cy, &op, BUSTER_TAPE_T_LDOUBLE);
                    }
                    else if (cx != TAPE_CLASS_F80 || !tape_class_in(cy, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80)))
                    {
                        tape_cc_bail(cc, "a conditional of a long double arm beside one that isn't an integer or a float, a double or a long double");
                    }
                    else
                    {
                        if (y->kind == TAPE_VALUE_FLAGS)
                        {
                            tape_cc_flags_to_reg(cc, y);
                        }
                        if (cy != TAPE_CLASS_F80)
                        {
                            tape_cc_convert(cc, y, cy, BUSTER_TAPE_T_LDOUBLE);
                        }
                        tape_cc_f80_to_memory(cc, y);
                        tape_cc_address(cc, y);
                        tape_cc_load_into(cc, y, TAPE_CLASS_PTR, TAPE_CLASS_PTR, xr);
                        cc->gp_free &= ~(1u << xr);
                    }
                    if (!widened)
                    {
                        tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                        *x = (TapeValue){ .type = BUSTER_TAPE_T_LDOUBLE, .kind = TAPE_VALUE_IND, .reg = (uint8_t)xr };
                    }
                }
                else if (__builtin_expect(((BUSTER_TAPE_CLASS_BIT(cx) | BUSTER_TAPE_CLASS_BIT(cy)) & (BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128))) != 0, 0) &&
                         (cx == TAPE_CLASS_F128 || cy == TAPE_CLASS_F128))
                {
                    // A __float128 result (#4246): each arm an object, the second converted to it and its address into
                    // the register the first's is in. (A first arm of an integer or a floating type is converted on its
                    // own path, tape_cc_arm_join_widened: `nan ? 0 : quad`, #4252.)
                    const bool widened = cx != TAPE_CLASS_F128 && cy == TAPE_CLASS_F128 && tape_class_in(cx, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT);
                    if (widened)
                    {
                        tape_cc_arm_join_widened(cc, x, y, cy, &op, BUSTER_TAPE_T_FLOAT128);
                    }
                    else if (cx != TAPE_CLASS_F128 || !tape_class_in(cy, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128)))
                    {
                        tape_cc_bail(cc, "a conditional whose second arm alone is a __float128, or one beside an arm that isn't arithmetic");
                    }
                    else
                    {
                        tape_cc_convert(cc, y, cy, BUSTER_TAPE_T_FLOAT128);
                        tape_cc_wide_to_memory(cc, y);
                        tape_cc_address(cc, y);
                        tape_cc_load_into(cc, y, TAPE_CLASS_PTR, TAPE_CLASS_PTR, xr);
                        cc->gp_free &= ~(1u << xr);
                    }
                    if (!widened)
                    {
                        tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                        *x = (TapeValue){ .type = BUSTER_TAPE_T_FLOAT128, .kind = TAPE_VALUE_IND, .reg = (uint8_t)xr };
                    }
                }
                else if (__builtin_expect(((BUSTER_TAPE_CLASS_BIT(cx) | BUSTER_TAPE_CLASS_BIT(cy)) & BUSTER_TAPE_CLASSES_WIDE128) != 0, 0))
                {
                    tape_cc_wide_arms(cc, x, y, cy, &op, arms);
                }
                else if (cx == TAPE_CLASS_RECORD || cy == TAPE_CLASS_RECORD)
                {
                    if (cx != cy || !tape_cc_record_copy_compatible(cc, x_type, y->type))
                    {
                        tape_cc_bail(cc, "a conditional between different record types");
                    }
                    else
                    {
                        tape_cc_address(cc, y);
                        tape_cc_load_into(cc, y, TAPE_CLASS_PTR, TAPE_CLASS_PTR, xr);
                        cc->gp_free &= ~(1u << xr);
                    }
                    tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                    // (A record that is no object, #3820.)
                    *x = (TapeValue){ .type = x_type, .kind = TAPE_VALUE_IND, .reg = (uint8_t)xr, .flags = BUSTER_TAPE_VALUE_TEMPORARY };
                }
                else if (tape_class_in(cx, BUSTER_TAPE_CLASSES_GP) && tape_class_in(cy, BUSTER_TAPE_CLASSES_GP))
                {
                    const uint32_t py = tape_class_promote(cy);
                    // A pointer beside an integer that is no null pointer constant: -Wconditional-type-mismatch (#4333).
                    if (__builtin_expect((cx == TAPE_CLASS_PTR) != (py == TAPE_CLASS_PTR), 0) &&
                        (cx == TAPE_CLASS_PTR ? !(y->kind == TAPE_VALUE_IMM && y->imm == 0) : (op.flags & BUSTER_TAPE_OP_NULL_ARM) == 0))
                    {
                        tape_cc_bail_warning(cc, BUSTER_TAPE_CONDITIONAL_MISMATCH_REASON);
                    }
                    const uint32_t cls = cx == TAPE_CLASS_PTR || py == TAPE_CLASS_PTR ? (uint32_t)TAPE_CLASS_PTR : (cx > py ? cx : py);
                    uint32_t type = cx == TAPE_CLASS_PTR ? x_type : (py == TAPE_CLASS_PTR ? y->type : tape_arithmetic_type(cls, x_type, y->type));
                    if (__builtin_expect((x_type | y->type) >= BUSTER_TAPE_ENUM_HANDLE, 0) && cls != TAPE_CLASS_PTR)
                    {
                        type = tape_cc_enum_arms(cc, x_type, y->type, type);
                    }
                    if (cx == TAPE_CLASS_PTR && py == TAPE_CLASS_PTR)
                    {
                        // A null pointer constant takes the other arm's type; a pointer to void makes the result one,
                        // with both arms' qualifiers; else the first arm's type with both's.
                        const bool x_null = (op.flags & BUSTER_TAPE_OP_NULL_ARM) != 0;
                        const bool y_null = y->kind == TAPE_VALUE_IMM && y->imm == 0;
                        if (x_null && !y_null)
                        {
                            type = y->type;
                        }
                        else if (!y_null)
                        {
                            type = tape_cc_pointer_join(cc, x_type, y->type);
                        }
                    }
                    if (y->kind == TAPE_VALUE_FLAGS)
                    {
                        tape_cc_flags_to_reg(cc, y);
                    }
                    // A result of 32 bits keeps what an arm leaves in the register's upper half: the second arm's
                    // narrowed value where it is already in that register (the load moves nothing), the first arm's
                    // negative constant (all 64 bits). The result is dirty then, as after a narrowing: a use that
                    // widens it extends it.
                    const bool kept = y->kind == TAPE_VALUE_REG && y->reg == xr && (y->flags & BUSTER_TAPE_VALUE_DIRTY) != 0 && !tape_class_in(cy, BUSTER_TAPE_CLASSES_NARROW);
                    const bool dirty = !tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE) && (kept || (op.flags & BUSTER_TAPE_OP_HIGH_ARM) != 0);
                    tape_cc_load_into(cc, y, cy, cls, xr);
                    cc->gp_free &= ~(1u << xr);
                    // The first arm's value where it is narrower than the result and signed: extended on its own path.
                    if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE) && cx == TAPE_CLASS_I32 && (op.flags & BUSTER_TAPE_OP_IMM_ARM) == 0)
                    {
                        const uint32_t over = tape_cc_jump(cc, 0);
                        tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                        tape_x_rr(cc, 0x63 | BUSTER_TAPE_X_W, xr, xr);
                        tape_cc_patch_chain(cc, over, tape_cc_here(cc));
                    }
                    else
                    {
                        tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                    }
                    *x = (TapeValue){ .type = type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)xr, .flags = (uint8_t)((dirty ? BUSTER_TAPE_VALUE_DIRTY : 0u) | (cls == TAPE_CLASS_PTR ? 0u : arms)) };
                }
                else if ((cx == TAPE_CLASS_PTR || cy == TAPE_CLASS_PTR) &&
                         tape_class_in(cx, BUSTER_TAPE_CLASSES_SCALAR) && tape_class_in(cy, BUSTER_TAPE_CLASSES_SCALAR))
                {
                    tape_cc_bail(cc, "a conditional between pointer and floating types");
                }
                else if (tape_class_in(cx, BUSTER_TAPE_CLASSES_SCALAR) && tape_class_in(cy, BUSTER_TAPE_CLASSES_SCALAR))
                {
                    // A floating result. The second arm converted and moved to the result's register; the first
                    // converted on its own path where it differs. (A double under #pragma clang fp eval_method(double),
                    // whose floating first arm the colon made one, tape_cc_arm_evaluated; under extended an integer's
                    // beside a floating arm, which would be a long double, leaves.)
                    const uint32_t eval = tape_cc_fp_eval(cc);
                    if (__builtin_expect(eval == TAPE_CLASS_F80, 0))
                    {
                        tape_cc_bail(cc, "a conditional of an integer and a floating arm under #pragma clang fp eval_method(extended)");
                    }
                    const uint32_t cls = cx == TAPE_CLASS_F64 || cy == TAPE_CLASS_F64 || eval != 0 ? TAPE_CLASS_F64 : TAPE_CLASS_F32;
                    const uint32_t type = tape_class_types[cls];
                    const bool x_float = tape_class_in(cx, BUSTER_TAPE_CLASSES_FLOAT);
                    if (y->kind == TAPE_VALUE_FLAGS)
                    {
                        tape_cc_flags_to_reg(cc, y);
                    }
                    // An integer arm made the other's float or double: its constant's check, a constant's own or the
                    // first arm's by its summary (#4726: `c ? x : 16777217`).
                    if (__builtin_expect((y->kind == TAPE_VALUE_IMM && !tape_class_in(cy, BUSTER_TAPE_CLASSES_FLOAT)) || (!x_float && ((op.c >> 24) & BUSTER_TAPE_VALUE_ARMS) != 0), 0))
                    {
                        tape_cc_arms_float_check(cc, y, cy, x_float ? 0u : op.c >> 24, type);
                    }
                    if (cy != cls)
                    {
                        tape_cc_convert(cc, y, cy, type);
                    }
                    tape_cc_to_xmm(cc, y, cls);
                    uint32_t result = y->reg;
                    if (x_float)
                    {
                        if (y->reg != xr)
                        {
                            tape_x_rr(cc, 0x28 | BUSTER_TAPE_X_0F, xr, y->reg);
                            cc->xmm_free |= 1u << y->reg;
                        }
                        cc->xmm_free &= ~(1u << xr);
                        result = xr;
                    }
                    if (cx != cls)
                    {
                        const uint32_t over = tape_cc_jump(cc, 0);
                        tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                        if (x_float)
                        {
                            tape_x_rr(cc, 0x5a | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F3, xr, xr);
                        }
                        else
                        {
                            if (cx == TAPE_CLASS_U64 || cx == TAPE_CLASS_PTR)
                            {
                                tape_cc_bail(cc, "a conditional between an unsigned 64-bit value and a floating one");
                            }
                            tape_x_rr(cc, 0x2a | BUSTER_TAPE_X_0F | (cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_F2 : BUSTER_TAPE_X_F3) | (cx == TAPE_CLASS_I64 || cx == TAPE_CLASS_U32 ? BUSTER_TAPE_X_W : 0u), result, xr);
                        }
                        tape_cc_patch_chain(cc, over, tape_cc_here(cc));
                    }
                    else
                    {
                        tape_cc_patch_chain(cc, op.b, tape_cc_here(cc));
                    }
                    *x = (TapeValue){ .type = type, .kind = TAPE_VALUE_XMM, .reg = (uint8_t)result, .flags = (uint8_t)arms };
                }
                else
                {
                    tape_cc_bail(cc, "a conditional whose arms' types the path doesn't join");
                }
                cc->vtop = x;
                if ((op.flags & BUSTER_TAPE_OP_LITERAL_ARM) != 0)
                {
                    tape_cc_format_joined(cc, x);
                }
            }
            break;
        }
        case TAPE_OP_SIZEOF:
        {
            TapeValue* const v = cc->vtop;
            if (__builtin_expect((before & BUSTER_TAPE_LAST_PACKED) != 0, 0))
            {
                tape_cc_packed_operand(cc, 0);
            }
            if (__builtin_expect(op.token == TAPE_KW_SIZEOF && (before & BUSTER_TAPE_LAST_ARRAY_DECAY) != 0, 0))
            {
                tape_cc_bail_warning(cc, "an array + or - made a pointer, as sizeof's operand (-Wsizeof-array-decay)");
            }
            const uint32_t cls = tape_cc_class(cc, v->type);
            uint64_t value = 1;
            // A parameter declared as an array is a pointer: clang asks whether its size was meant (#3820). So does
            // a pointer object's size as a memory function's length beside the same pointer (tape_cc_sizeof_pointer).
            if (__builtin_expect(v->kind == TAPE_VALUE_LOCAL && (v->sym & BUSTER_TAPE_LOCAL_ARRAY_PARAM) != 0, 0))
            {
                tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_SIZEOF_ARRAY_ARGUMENT, "sizeof of a parameter declared as an array (-Wsizeof-array-argument)");
            }
            if (__builtin_expect(cls == TAPE_CLASS_PTR, 0))
            {
                tape_cc_sizeof_pointer(cc, v);
            }
            if (__builtin_expect(op.token == TAPE_KW_SIZEOF, 0))
            {
                tape_cc_sizeof_memory_shape(cc, v, 0);
            }
            // __alignof__ of a name or a member is its declaration's alignment in clang (an aligned attribute's, even
            // below the type's, a packed record's member's 1): once the unit declared an alignment, the path takes a
            // file-scope array's alone (tape_cc_alignof_declared) and leaves for any other object; before, every name's
            // and member's is its type's.
            uint32_t declared = 0;
            if (__builtin_expect(op.token == TAPE_KW_ALIGNOF && (cc->declared_alignment & (BUSTER_TAPE_KINDS_MEMORY >> v->kind)) != 0, 0))
            {
                declared = tape_cc_alignof_declared(cc, v, op.a);
            }
            bool variable = false;
            if (cls == TAPE_CLASS_BITFIELD || cls == TAPE_CLASS_UNSUPPORTED || (cls != TAPE_CLASS_VOID && cls != TAPE_CLASS_FUNCTION && !tape_cc_type_complete(cc, v->type)))
            {
                // (A variable length array's is its slot's, read below, c_tape_vla.c. A direct VLA object
                // (`TAPE_VALUE_IND_SLOT`, `sizeof(a)`) needs no runtime operand evaluation; an indirect one
                // (`sizeof(*p)`) takes it only where its operand had no call or volatile read (tape_cc_vla_sizeof_indirect).)
                variable = cls == TAPE_CLASS_ARRAY && op.token == TAPE_KW_SIZEOF &&
                           ((v->kind == TAPE_VALUE_IND_SLOT && tape_cc_is_variable(cc, v->type)) ||
                            (__builtin_expect(tape_cc_vla_sizeof_indirect(cc, &op, v), 0)));
                // (An indirect one's operand is evaluated after all, as the full pipeline warns of its reads
                // (TransformToPotentiallyEvaluated): a still-unset local read in reached code leaves here, as an
                // evaluated read of one does. op.a is the count at the open with reached code in its top bit.)
                if (variable && v->kind == TAPE_VALUE_IND && (op.a & 0x40000000u) != 0 &&
                    cc->unevaluated_unset_reads != (op.a & 0x3fffffffu))
                {
                    tape_cc_bail_warning(cc, "a local object read before anything writes it in a variable array's sizeof (-Wuninitialized)");
                }
                if (!variable)
                {
                    tape_cc_bail(cc, "sizeof of a value whose type has no size");
                }
            }
            else if (cls != TAPE_CLASS_VOID && cls != TAPE_CLASS_FUNCTION)
            {
                value = op.token == TAPE_KW_SIZEOF ? tape_cc_size(cc, v->type) : declared != 0 ? declared : tape_cc_align(cc, v->type);
            }
            else if (cls == TAPE_CLASS_FUNCTION && op.token == TAPE_KW_ALIGNOF)
            {
                // A function's alignment is 4 in clang, its size 1 as void's (GNU's).
                value = 4;
            }
            cc->last_sizeof_type = v->type;
            // (An external object read through the GOT keeps its symbol in its IND, and a variable length array is
            // reached through its slot: names too, #4729.)
            // (A member read through a pointer or a register is an object for the division check too (#4744).)
            const bool object = (cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_PTR) &&
                                (v->kind == TAPE_VALUE_LOCAL || v->kind == TAPE_VALUE_GLOBAL || v->kind == TAPE_VALUE_GLOBAL_GOT || v->kind == TAPE_VALUE_TLS ||
                                 v->kind == TAPE_VALUE_IND_SLOT || v->kind == TAPE_VALUE_IND || v->kind == TAPE_VALUE_REG || v->kind == TAPE_VALUE_REG_DISP);
            tape_cc_discard(cc, v);
            tape_cc_dead_leave(cc);
            cc->unevaluated -= 1;
            cc->last = op.token == TAPE_KW_SIZEOF ? BUSTER_TAPE_LAST_SIZEOF | (uint32_t)object * BUSTER_TAPE_LAST_SIZEOF_OBJECT : 0;
            const uint32_t sized = cc->last_sizeof_type;
            *v = (TapeValue){ .type = BUSTER_TAPE_T_ULONG, .kind = TAPE_VALUE_IMM, .imm = (int64_t)value };
            if (__builtin_expect(variable, 0))
            {
                tape_cc_vla_sizeof(cc, v, sized);
            }
            break;
        }
        default:
            tape_cc_bail(cc, "an expression that ends inside parentheses, brackets or a call");
            break;
    }
    BUSTER_TAPE_STREAM_REDUCED(cc);
}

// ---------------------------------------------------------------------------------------------------------------------
// Contraction (#4451). Clang's `on` fuses a floating product and the sum or difference it is an operand of (tryEmitFMulAdd:
// `a * b + c`, `c - a * b`, `-(a * b) + c`, `x += a * b`) into one FMA where the target has it, which rounds once; the
// path fuses the shapes it can and leaves a unit with any other to the full pipeline (#1239), which fuses as clang
// does. Each floating or floating vector product made marks its place on the value stack, with its type;
// a unary operator, a cast to the same type, a conditional's arms and a comma's right operand carry it (wider than
// clang's). A + or - of an operand marked and still of that type is fused where its product is the last instruction
// made (tape_cc_fma_fuse: `a * b + c`, `c - a * b` of scalars; a compound assignment's, `x += a * b`, its product taken
// back before the object's load, tape_cc_fma_take), and leaves otherwise (a negated or a vector's product, one an
// operand's code follows). The marks last a statement; none is made where the target has no FMA, contraction is off
// and no pragma may set it, or in code that isn't kept.

// Whether clang may contract here: the unit's target has FMA, or the function's target attribute may give it; and
// contraction is on: the scope's pragma's (BUSTER_TAPE_FP_STATE_CONTRACT, #4252), or the unit's where none set it. (Off
// and fast don't fuse at -O0.)
static __attribute__((noinline, cold)) bool tape_cc_fma_contracts(TapeCC* cc)
{
    const uint32_t unit = tape_cc_target_unit(cc);
    const uint32_t contraction = (uint32_t)cc->bindings[BUSTER_TAPE_FP_SLOT].imm & BUSTER_TAPE_FP_STATE_CONTRACT;
    const bool fma = (unit & BUSTER_C_TAPE_FEATURE_FMA) != 0 || (cc->function_target & BUSTER_TAPE_TARGET_ATTRIBUTE) != 0;
    const bool on = contraction == 0 ? (unit & BUSTER_C_TAPE_FEATURE_CONTRACT) != 0 : contraction == BUSTER_TAPE_FP_STATE_ON;
    return fma && on && cc->dead == 0;
}

// The value at `slot`, a floating product just made: marked where clang may contract.
static void tape_cc_fma_product(TapeCC* cc, uint32_t slot)
{
    if (slot < BUSTER_TAPE_VALUE_STACK && tape_cc_fma_contracts(cc))
    {
        cc->fma_marks[slot >> 6] |= UINT64_C(1) << (slot & 63u);
        cc->fma_types[slot] = cc->values[slot].type;
        cc->fma_marked = 1;
    }
}

// Whether the place at `slot` is marked and its value still the product's type (a conversion ends a contraction).
// Qualifiers are not the type for this (#4919): a volatile operand's product keeps its place.
static inline uint32_t tape_cc_fma_mark(const TapeCC* cc, uint32_t slot)
{
    const uint32_t marked = slot < BUSTER_TAPE_VALUE_STACK ? (uint32_t)(cc->fma_marks[slot >> 6] >> (slot & 63u)) & 1u : 0u;
    return marked & (uint32_t)(marked != 0 && tape_cc_unqualified(cc->values[slot].type) == tape_cc_unqualified(cc->fma_types[slot]));
}

// An expression starts above the value stack's top: the places it takes hold no product yet (an initializer's earlier
// element's, a declarator's, were consumed there).
// (A comma's left value, dropped, from its own place.)
static __attribute__((noinline, cold)) void tape_cc_fma_clear_from(TapeCC* cc, uint32_t slot)
{
    for (uint32_t k = slot; k < BUSTER_TAPE_VALUE_STACK; k += 1)
    {
        cc->fma_marks[k >> 6] &= ~(UINT64_C(1) << (k & 63u));
    }
}

static inline void tape_cc_fma_above(TapeCC* cc)
{
    tape_cc_fma_clear_from(cc, (uint32_t)(cc->vtop - cc->values) + 1u);
}

// A binary operator's or an assignment's operands at `slot` and the one above it, while some place is marked: a sum or
// a difference (or its compound assignment) of a marked one leaves; the operator's result is no product.
// Whether the product at `product` stays one in an operation with the value at `other`: that operation's type is the
// product's (the other an integer, or a floating type no wider; a vector of the same type), not one it converts to.
static bool tape_cc_fma_kept(const TapeCC* cc, uint32_t product, uint32_t other)
{
    const uint32_t type = cc->values[product].type;
    const uint32_t other_type = tape_cc_unqualified(cc->values[other].type);
    const uint32_t cls = tape_cc_class(cc, type);
    const uint32_t other_class = tape_cc_class(cc, other_type);
    const bool vector = !tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT);
    if (!vector)
    {
        return tape_class_in(other_class, BUSTER_TAPE_CLASSES_INTEGER) || other_class == TAPE_CLASS_F32 || other_class == cls;
    }
    // A vector product with a scalar other operand (#4919): the operation stays the vector's, as a scalar
    // product's does with an integer or a float no wider than its element.
    const uint32_t element_class = tape_cc_class(cc, cc->types[tape_cc_unqualified(type) >> BUSTER_TAPE_TYPE_SHIFT].inner);
    return other_type == tape_cc_unqualified(type) || tape_class_in(other_class, BUSTER_TAPE_CLASSES_INTEGER) || other_class == TAPE_CLASS_F32 ||
           other_class == element_class;
}

// Whether the product at `slot` is the last instruction made, its value where it made it, and the path can fuse there:
// a scalar's, the unit's target with FMA (no target attribute's), no evaluation method or runtime environment (a
// contraction pragma's scope is the state's, #4252: tape_cc_fma_contracts), and not the stream's variant,
// whose sink has the product already.
static bool tape_cc_fma_last(TapeCC* cc, uint32_t slot)
{
#if BUSTER_TAPE_STREAM
    (void)cc;
    (void)slot;
    return false;
#else
    const TapeValue* const v = cc->values + slot;
    return slot == cc->fma_slot && v->kind == TAPE_VALUE_XMM && v->reg == cc->fma_reg &&
           (uint32_t)(cc->cp - cc->text) == cc->fma_end && cc->compiled->reloc_counts[TAPE_SECTION_TEXT] == cc->fma_relocs_end &&
           tape_class_in(tape_cc_class(cc, v->type), BUSTER_TAPE_CLASSES_FLOAT) && (tape_cc_target_unit(cc) & BUSTER_C_TAPE_FEATURE_FMA) != 0 &&
           (cc->function_target & BUSTER_TAPE_TARGET_ATTRIBUTE) == 0 && tape_cc_fp_eval(cc) == 0 && !tape_cc_fp_runtime(cc);
#endif
}

// Whether the left product at `slot`, which code for the other operand followed, can be made again from its operands'
// sources: each a constant, a static object's, or a named local's (not a temporary's slot, which the code since may
// reuse), none volatile, and no effect since (an assignment, ++, --, a call: tape_cc_init_effects), so that they hold
// what they held; with the conditions tape_cc_fma_last asks of a product but its place in the code.
static bool tape_cc_fma_again(TapeCC* cc, uint32_t slot)
{
#if BUSTER_TAPE_STREAM
    (void)cc;
    (void)slot;
    return false;
#else
    const TapeValue* const v = cc->values + slot;
    bool sources = true;
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        const TapeValue* const source = i == 0 ? &cc->fma_a_source : &cc->fma_b_source;
        const bool named = source->kind == TAPE_VALUE_LOCAL && source->reg == TAPE_RBP && source->disp >= -cc->locals;
        sources = sources && (source->kind == TAPE_VALUE_IMM || source->kind == TAPE_VALUE_GLOBAL || named) && (source->type & BUSTER_TAPE_TYPE_VOLATILES) == 0;
    }
    return sources && slot == cc->fma_slot && v->kind == TAPE_VALUE_XMM && v->reg == cc->fma_reg &&
           cc->seq_mods + cc->calls == cc->fma_effects && tape_class_in(tape_cc_class(cc, v->type), BUSTER_TAPE_CLASSES_FLOAT) &&
           (tape_cc_target_unit(cc) & BUSTER_C_TAPE_FEATURE_FMA) != 0 && (cc->function_target & BUSTER_TAPE_TARGET_ATTRIBUTE) == 0 &&
           tape_cc_fp_eval(cc) == 0 && !tape_cc_fp_runtime(cc);
#endif
}

// Whether the left product at `slot`, which other code followed, can be unmade where it is (#4252: tier1_pipeline_benchmark.c's
// `(double)time.tv_sec * 1e9 + (double)time.tv_nsec`, whose first operand is computed): its instruction becomes a nop
// of its length (one of 8 or 9 bytes where its relocation patches its last four, which the nop's displacement
// takes), its register holds its first operand still, and its factor is loaded again from where it came from (a
// constant, a static object or a named local, not volatile), with no assignment, ++, -- or call since.
static bool tape_cc_fma_unmade(TapeCC* cc, uint32_t slot)
{
#if BUSTER_TAPE_STREAM
    (void)cc;
    (void)slot;
    return false;
#else
    const TapeValue* const v = cc->values + slot;
    const TapeValue* const source = &cc->fma_b_source;
    const bool named = source->kind == TAPE_VALUE_LOCAL && source->reg == TAPE_RBP && source->disp >= -cc->locals;
    const bool reloadable = (source->kind == TAPE_VALUE_IMM || source->kind == TAPE_VALUE_GLOBAL || named) && (source->type & BUSTER_TAPE_TYPE_VOLATILES) == 0;
    const uint32_t length = cc->fma_end - cc->fma_at;
    const uint32_t relocs = cc->fma_relocs_end - cc->fma_relocs_at;
    const bool patched = relocs == 1u && (length == 8u || length == 9u) && cc->compiled->relocs[TAPE_SECTION_TEXT][cc->fma_relocs_at].offset == cc->fma_end - 4u;
    return reloadable && (relocs == 0 || patched) && slot == cc->fma_slot && v->kind == TAPE_VALUE_XMM && v->reg == cc->fma_reg &&
           cc->seq_mods + cc->calls == cc->fma_effects && tape_class_in(tape_cc_class(cc, v->type), BUSTER_TAPE_CLASSES_FLOAT) &&
           (tape_cc_target_unit(cc) & BUSTER_C_TAPE_FEATURE_FMA) != 0 && (cc->function_target & BUSTER_TAPE_TARGET_ATTRIBUTE) == 0 &&
           tape_cc_fp_eval(cc) == 0 && !tape_cc_fp_runtime(cc);
#endif
}

static __attribute__((noinline, cold)) void tape_cc_fma_operands(TapeCC* cc, uint32_t token, uint32_t slot)
{
    const bool left = tape_cc_fma_mark(cc, slot) != 0 && tape_cc_fma_kept(cc, slot, slot + 1u);
    const bool right = tape_cc_fma_mark(cc, slot + 1u) != 0 && tape_cc_fma_kept(cc, slot + 1u, slot);
    const bool sum = token == TAPE_PLUS || token == TAPE_MINUS;
    const bool compound = token == TAPE_PLUS_ASSIGN || token == TAPE_MINUS_ASSIGN;
    // Clang fuses the left operand's product where both are; the path fuses the one its last instruction made. A
    // compound assignment's is its right operand's (its left is the object).
    const uint32_t fuse = (!sum && !compound) || cc->dead != 0 ? 0u
                          : left && sum ? (tape_cc_fma_last(cc, slot) ? 1u : (tape_cc_fma_again(cc, slot) ? 3u : (tape_cc_fma_unmade(cc, slot) ? 5u : 0u)))
                                        : (right && tape_cc_fma_last(cc, slot + 1u) ? 2u : 0u);
    cc->fma_fuse = fuse;
    if (fuse == 0 && ((sum && (left || right)) || (compound && right)) && cc->dead == 0)
    {
        tape_cc_bail(cc, "a floating product's sum or difference, which clang fuses where the target has FMA (#4451)");
    }
    for (uint32_t k = slot; k < slot + 2u && k < BUSTER_TAPE_VALUE_STACK; k += 1)
    {
        cc->fma_marks[k >> 6] &= ~(UINT64_C(1) << (k & 63u));
    }
}

static __attribute__((noinline)) void tape_cc_reduce(TapeCC* cc)
{
    const TapeOp op = *cc->otop;
    cc->otop -= 1;
    // An operator's value has no effect of its own (#3820): the ones that have set it again, and && and || and the
    // conditional take their operands'.
    const uint32_t before = cc->last;
    cc->last = 0;
    BUSTER_TAPE_STREAM_REDUCE(cc, &op);
    if (op.kind == TAPE_OP_BINARY)
    {
        const uint32_t at = op.token - TAPE_STAR;
        // (And where a place holds a product, the operands' contraction: #4451, one test for both.)
        if (__builtin_expect((((op.a | before) & tape_binary_triggers[at]) | cc->fma_marked) != 0, 0))
        {
            if (((op.a | before) & tape_binary_triggers[at]) != 0)
            {
                tape_cc_precedence_check(cc, op.token, op.a, before);
            }
            if (cc->fma_marked != 0)
            {
                tape_cc_fma_operands(cc, op.token, (uint32_t)(cc->vtop - 1 - cc->values));
            }
        }
        if (__builtin_expect(((op.a | before) & BUSTER_TAPE_LAST_PACKED) != 0, 0))
        {
            tape_cc_packed_operand(cc, 0);
        }
        uint32_t shape = tape_binary_shapes[at];
        if (((BUSTER_TAPE_BINARY_OPERANDS >> at) & 1u) != 0)
        {
            shape |= tape_cc_operands_check(cc, op.token, op.a, before);
        }
        else if ((shape & BUSTER_TAPE_LAST_BITWISE) != 0)
        {
            shape |= (BUSTER_TAPE_TRUTH(cc, op.a, cc->vtop - 1) & BUSTER_TAPE_TRUTH(cc, before, cc->vtop)) * BUSTER_TAPE_LAST_TRUTH;
        }
        const TapeValue* const a = cc->vtop - 1;
        const TapeValue* const b = cc->vtop;
        // (A | of one nonzero constant: the -Wall variant's, BUSTER_TAPE_LAST_WALL_OR.)
        shape |= (uint32_t)(op.token == TAPE_PIPE && BUSTER_TAPE_LAST_WALL_OR != 0 && (a->kind == TAPE_VALUE_IMM) != (b->kind == TAPE_VALUE_IMM) &&
                            (a->kind == TAPE_VALUE_IMM ? a->imm : b->imm) != 0) * BUSTER_TAPE_LAST_WALL_OR;
        if (op.token == TAPE_SLASH && op.b != 0 && (before & BUSTER_TAPE_LAST_SIZEOF) != 0)
        {
            tape_cc_sizeof_division(cc, op.b, cc->last_sizeof_type, (uint64_t)b->imm);
        }
        else if (op.token == TAPE_CARET && a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM &&
                 (a->imm == 10 || (a->imm == 2 && (uint64_t)b->imm <= 64)))
        {
            tape_cc_bail_warning(cc, "literal XOR the full pipeline checks (-Wxor-used-as-pow)");
        }
#if BUSTER_TAPE_WALL
        // (Which operands are truths, for -Wsign-compare's check in the comparison: tape_wall_truths.)
        tape_wall_truths(cc, BUSTER_TAPE_TRUTH(cc, op.a, a) | (BUSTER_TAPE_TRUTH(cc, before, b) << 1));
#endif
        tape_cc_binary(cc, op.token, cc->vtop - 1, cc->vtop);
#if BUSTER_TAPE_WALL
        tape_wall_truths(cc, 0);
#endif
        cc->vtop -= 1;
        // (A signed << alone is -Wint-in-bool-context's: an unsigned one's truth is quiet.)
        cc->last |= shape | BUSTER_TAPE_LAST_MADE | (uint32_t)(op.token == TAPE_SHL && BUSTER_TAPE_LAST_WALL_SHIFT != 0 && tape_class_in(tape_cc_class(cc, cc->vtop->type), BUSTER_TAPE_CLASSES_SIGNED)) *
                                BUSTER_TAPE_LAST_WALL_SHIFT;
    }
    else if (op.kind == TAPE_OP_ASSIGN)
    {
        if (__builtin_expect((cc->fma_marked & (uint32_t)(op.token != TAPE_ASSIGN)) != 0, 0))
        {
            tape_cc_fma_operands(cc, op.token, (uint32_t)(cc->vtop - 1 - cc->values));
        }
        tape_cc_assign(cc, op.token, before, op.flags & BUSTER_TAPE_OP_DECLARATION);
        // An assignment's value is no object, though it may stay the object's place (#4719): marked without a branch.
        cc->vtop->flags |= (uint8_t)(((BUSTER_TAPE_KINDS_MEMORY >> cc->vtop->kind) & 1u) * BUSTER_TAPE_VALUE_TEMPORARY);
        BUSTER_TAPE_WALL_ASSIGNED(cc, &op);
    }
    else if (op.kind == TAPE_OP_UNARY)
    {
        // (A unary operator on the last product makes it another value: no fusion takes it, #4451.)
        cc->fma_slot |= 0u - (uint32_t)((uint32_t)(cc->vtop - cc->values) == cc->fma_slot);
        if (__builtin_expect((before & BUSTER_TAPE_LAST_PACKED) != 0, 0))
        {
            tape_cc_packed_operand(cc, 0);
        }
        switch (op.token)
        {
            case TAPE_STAR: tape_cc_deref(cc, cc->vtop, true); break;
            case TAPE_AMP:
            {
                const TapeValue* const v = cc->vtop;
                if (__builtin_expect((v->flags & (BUSTER_TAPE_VALUE_OWN_CONST | BUSTER_TAPE_VALUE_TEMPORARY)) != 0, 0) && ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
                {
                    if ((v->flags & BUSTER_TAPE_VALUE_TEMPORARY) != 0)
                    {
                        tape_cc_bail(cc, "the address of something that isn't an object");
                    }
                    else if ((tape_cc_own_qualifiers(v->type) & BUSTER_TAPE_QUALIFIER_CONST) == 0 && cc->otop->kind != TAPE_OP_CAST && cc->otop->kind != TAPE_OP_SIZEOF)
                    {
                        tape_cc_bail(cc, "the address of a pointer that is const itself, but a cast's operand");
                    }
                }
                const bool element = v->kind == TAPE_VALUE_IND && v->index != 0;
                const bool symbol = v->kind == TAPE_VALUE_GLOBAL || v->kind == TAPE_VALUE_GLOBAL_GOT || (v->kind == TAPE_VALUE_IND && v->sym != 0);
                const bool weak = symbol && (cc->compiled->syms[v->sym].flags & BUSTER_TAPE_SYM_WEAK) != 0;
                const uint32_t packed = __builtin_expect(cc->packed_records != 0, 0) && tape_cc_value_same(v, &cc->misaligned) ? tape_cc_address_packed(cc, cc->vtop) : 0u;
                tape_cc_address(cc, cc->vtop);
                cc->last = (uint32_t)(!element && !weak) * BUSTER_TAPE_LAST_ADDRESS | packed;
                break;
            }
            case TAPE_INC:
            case TAPE_DEC:
                tape_cc_incdec(cc, op.token, false, true);
                // (A prefix ++'s or --'s value is no object either, #4719.)
                cc->vtop->flags |= (uint8_t)(((BUSTER_TAPE_KINDS_MEMORY >> cc->vtop->kind) & 1u) * BUSTER_TAPE_VALUE_TEMPORARY);
                break;
            default:
            {
                const uint32_t cls = tape_cc_class(cc, cc->vtop->type);
                const uint32_t truth = ((before & BUSTER_TAPE_LAST_TRUTH) != 0) | (cls == TAPE_CLASS_BOOL);
                const uint32_t bang = op.token == TAPE_BANG;
                if (bang != 0)
                {
                    BUSTER_TAPE_WALL_TRUTH(cc, before);
                }
                cc->last = before & (BUSTER_TAPE_LAST_ADDRESS | BUSTER_TAPE_LAST_CONSTANT_TRUTH);
                // `!(1 << 3)`: a constant's truth clang knows, which the fold below doesn't ask (#4730).
                if (__builtin_expect(bang & (uint32_t)((before & BUSTER_TAPE_LAST_CONSTANT_TRUTH) != 0) & (uint32_t)(cc->vtop->kind == TAPE_VALUE_IMM), 0))
                {
                    tape_cc_bail_warning(cc, "a truth clang knows: an address, a conditional of nonzero constants, a shift of constants");
                }
                if (__builtin_expect(bang & ((cls == TAPE_CLASS_ARRAY) | (cls == TAPE_CLASS_FUNCTION)), 0) && tape_cc_designator_known(cc, cc->vtop))
                {
                    tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_POINTER_BOOL_CONVERSION, "an array or a function as a truth (-Wpointer-bool-conversion)");
                }
                tape_cc_unary(cc, op.token, cc->vtop);
                if (__builtin_expect(cc->vtop->kind == TAPE_VALUE_IMM && (cc->vtop->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
                {
                    cc->vtop->flags &= (uint8_t)~BUSTER_TAPE_VALUE_CHAR;
                }
                cc->vtop->flags |= (uint8_t)(((BUSTER_TAPE_KINDS_MEMORY >> cc->vtop->kind) & 1u) * BUSTER_TAPE_VALUE_TEMPORARY);
                cc->last = (uint32_t)((op.token == TAPE_MINUS) | (op.token == TAPE_TILDE)) * BUSTER_TAPE_LAST_SIGN_BITS |
                           bang * (BUSTER_TAPE_LAST_TRUTH | (truth ^ 1u) * BUSTER_TAPE_LAST_NOT) | (op.token == TAPE_PLUS) * (truth * BUSTER_TAPE_LAST_TRUTH | BUSTER_TAPE_LAST_UNARY_PLUS);
                break;
            }
        }
    }
    else
    {
        // (A conditional's arms' marks are its value's, #4451; a cast of the last product, or a conditional of it, makes
        // another value, which no fusion takes. A cast or a unary operator of the value after it, a sum's right
        // operand's, leaves it the product, #4252: a conditional whose second arm is that value takes it, which
        // tape_cc_reduce_slow's case makes so that no other kind tests it.)
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        cc->fma_slot |= 0u - (uint32_t)(top == cc->fma_slot);
        uint32_t arms = 0;
        if (__builtin_expect((cc->fma_marked & (uint32_t)(op.kind == TAPE_OP_TERNARY) & (uint32_t)(top != 0)) != 0, 0))
        {
            arms = tape_cc_fma_mark(cc, top - 1u) | tape_cc_fma_mark(cc, top);
        }
        tape_cc_reduce_slow(cc, op, before);
        if (__builtin_expect(arms != 0, 0))
        {
            tape_cc_fma_product(cc, (uint32_t)(cc->vtop - cc->values));
        }
    }
}

typedef enum TapeExprState
{
    TAPE_EXPR_OPERAND,
    TAPE_EXPR_OPERATOR,
    TAPE_EXPR_END,
    TAPE_EXPR_SPECIAL_COMMA,   // the comma of a va_arg or of a _Generic was taken,
    TAPE_EXPR_SPECIAL_CLOSE    // or a _Generic's parenthesis
} TapeExprState;

// A comma's value, in its parentheses (#3820): no object, and an array there a pointer, which sizeof's operand made so
// is -Wsizeof-array-decay's (wider: any operand that isn't evaluated).
static __attribute__((noinline, cold)) void tape_cc_comma_value(TapeCC* cc, TapeValue* v)
{
    if (__builtin_expect(v->kind == TAPE_VALUE_IMM && (v->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
    {
        v->flags &= (uint8_t)~BUSTER_TAPE_VALUE_CHAR;
    }
    if (cc->unevaluated != 0 && tape_cc_class(cc, v->type) == TAPE_CLASS_ARRAY)
    {
        tape_cc_bail_warning(cc, "an array a comma made a pointer, in an operand that isn't evaluated (-Wsizeof-array-decay)");
    }
    tape_cc_not_object(cc, v);
}

// `)`: a parenthesis or a call closes (the token is the caller's to take), or the expression ends before it.
static inline __attribute__((always_inline)) TapeExprState tape_expr_close_paren(TapeCC* cc)
{
    while (cc->otop->prec != 0)
    {
        tape_cc_reduce(cc);
    }
    TapeExprState state = TAPE_EXPR_END;
    const uint32_t kind = cc->otop->kind;
    if (kind == TAPE_OP_PAREN)
    {
        if (__builtin_expect(cc->otop->token != 0, 0))
        {
            state = TAPE_EXPR_SPECIAL_CLOSE;
        }
        else
        {
            // Parentheses keep a value's effects and truth, and make an == in them one in parentheses; a comma at
            // their level makes it the value, no unary operator's (#3820).
            // A parenthesis a macro wrote makes no == one in parentheses, as clang's.
            // (The marks the frame's flags change are rare: one test, then the frame's flags.)
            const uint32_t last = cc->last;
            cc->last = last & BUSTER_TAPE_LAST_THROUGH_PARENS;
            if (__builtin_expect((last & (BUSTER_TAPE_LAST_SIGN_BITS | BUSTER_TAPE_LAST_EQ_OBJECT | BUSTER_TAPE_LAST_PAREN_EQ)) != 0, 0))
            {
                const uint32_t flags = cc->otop->flags;
                const uint32_t equality = ((last >> 10) | (last >> 11)) & 1u & ~(flags >> 1);
                cc->last = (last & BUSTER_TAPE_LAST_THROUGH_PARENS & ~((flags & BUSTER_TAPE_OP_COMMA) * BUSTER_TAPE_LAST_SIGN_BITS)) | (equality * BUSTER_TAPE_LAST_PAREN_EQ);
            }
            // (A parenthesis's value isn't the literal it holds, for -Wstring-plus-char: #4729.)
            if (__builtin_expect(cc->vtop->kind == TAPE_VALUE_IMM && (cc->vtop->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
            {
                cc->vtop->flags &= (uint8_t)~BUSTER_TAPE_VALUE_CHAR;
            }
            // A comma at their level makes the value no object (#3820), and marks it a comma's (#4514).
            if (__builtin_expect((cc->otop->flags & BUSTER_TAPE_OP_COMMA) != 0, 0))
            {
                tape_cc_comma_value(cc, cc->vtop);
                cc->last = (cc->last & ~BUSTER_TAPE_LAST_ARRAY_DECAY) | BUSTER_TAPE_LAST_COMMA;
            }
            cc->otop -= 1;
            state = TAPE_EXPR_OPERATOR;
        }
    }
    else if (kind == TAPE_OP_CALL)
    {
        tape_cc_call(cc);
        state = TAPE_EXPR_OPERATOR;
    }
    return state;
}

// Whether the tokens from AT are the integer literal 0, in parentheses or not, and an operand's end: a comma whose right
// operand that is has no unused value (`(x = y, 0)`, clang's idiom for hiding an assignment's result, #3820).
static __attribute__((cold, noinline)) bool tape_cc_literal_zero_at(const TapeCC* cc, uint32_t at)
{
    const uint8_t* const k = cc->kinds + at;
    const uint32_t* const d = cc->data + at;
    const uint32_t first = k[0] == TAPE_LPAREN ? 1u : 0u;
    const uint32_t end = k[first + 1u + first];
    const bool closed = first == 0 || k[2] == TAPE_RPAREN;
    return k[first] == TAPE_INT && d[first] == 0 && closed &&
           (end == TAPE_RPAREN || end == TAPE_SEMI || end == TAPE_COMMA || end == TAPE_COLON || end == TAPE_RBRACKET || end == TAPE_RBRACE);
}

// `,`: an argument ends, or the comma operator drops its left value, or the expression ends before it. The comma is
// the window's token at `comma`.
static inline __attribute__((always_inline)) TapeExprState tape_expr_comma(TapeCC* cc, uint32_t mode, uint32_t comma)
{
    while (cc->otop->prec != 0)
    {
        tape_cc_reduce(cc);
    }
    TapeExprState state = TAPE_EXPR_OPERAND;
    const uint32_t kind = cc->otop->kind;
    if (kind == TAPE_OP_CALL)
    {
        // An argument that is a 0 an operation made (#3820, tape_cc_call): the call's flags keep it, a bit for each of the
        // first fifteen and one for the rest, the flags' low eight and the token's high ones (BUSTER_TAPE_CALL_MARKS).
        // The next argument starts without an operation of its own.
        const uint32_t argument = (uint32_t)(cc->vtop - cc->values) - cc->otop->a - 1u;
        const uint32_t slot = BUSTER_TAPE_ARGUMENT_BIT(argument);
        const uint32_t mark = BUSTER_TAPE_ARGUMENT_MARK(cc->vtop, cc->last) << slot;
        if (__builtin_expect((cc->last & BUSTER_TAPE_LAST_WALL_SHIFT) != 0, 0))
        {
            BUSTER_TAPE_WALL_ARGUMENT(cc, cc->values + cc->otop->a, argument, cc->last);
        }
        if (__builtin_expect((cc->last & BUSTER_TAPE_LAST_CONSTANT_TRUTH) != 0, 0))
        {
            tape_cc_truth_argument(cc, cc->values + cc->otop->a, argument);
        }
        cc->otop->flags |= (uint8_t)mark;
        cc->otop->token |= (uint8_t)(mark >> 8);
        cc->last = 0;
        // The argument's condition can't wait under the next one's code.
        if (cc->vtop->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, cc->vtop);
        }
        if (__builtin_expect(cc->vtop >= cc->argument_limit, 0))
        {
            // The stack full, or a __builtin_expect's second argument (#4207).
            state = tape_cc_argument_watch(cc) ? TAPE_EXPR_END : state;
        }
    }
    else if (kind == TAPE_OP_BASE && (mode & BUSTER_TAPE_EXPR_NO_COMMA) != 0)
    {
        state = TAPE_EXPR_END;
    }
    else if (__builtin_expect(kind == TAPE_OP_PAREN && cc->otop->token != 0, 0))
    {
        state = TAPE_EXPR_SPECIAL_COMMA;
    }
    else
    {
        BUSTER_TAPE_STREAM_COMMA(cc);
        BUSTER_TAPE_WALL_DISCARDED(cc, cc->last);
        tape_cc_dead_check(cc);
        if (__builtin_expect((cc->last & BUSTER_TAPE_LAST_PACKED) != 0, 0))
        {
            tape_cc_packed_operand(cc, 0);
        }
        if (__builtin_expect(cc->constant != 0 && cc->constant_p == 0 && cc->unevaluated == 0, 0))
        {
            // The right operand's value alone cannot prove that the whole initializer is constant. The full
            // checker distinguishes GNU constant commas from a discarded read or effect that requires evaluation.
            // (__builtin_constant_p's argument isn't one: TapeCC.unseen marks its commas for the answer.)
            tape_cc_bail(cc, "a comma operator in a constant initializer");
        }
        if (__builtin_expect(BUSTER_TAPE_DISCARDED(cc), 0))
        {
            tape_cc_bail_warning(cc, "a comma's left operand without an effect (-Wunused-value)");
        }
        if (kind == TAPE_OP_PAREN || kind == TAPE_OP_BASE)
        {
            cc->otop->flags |= BUSTER_TAPE_OP_COMMA;
        }
        // A left operand that isn't a constant: clang's fold of __builtin_constant_p's argument stops at it (#4122).
        cc->unseen |= (uint32_t)(cc->vtop->kind != TAPE_VALUE_IMM);
        // The right operand's operations are the value's; a literal 0 has none, and hides the left one's.
        cc->last = __builtin_expect(cc->kinds[comma + 1u] == TAPE_INT || cc->kinds[comma + 1u] == TAPE_LPAREN, 0) && tape_cc_literal_zero_at(cc, comma + 1u) ? BUSTER_TAPE_LAST_EFFECT : 0u;
        if (__builtin_expect(cc->fma_marked != 0, 0))
        {
            tape_cc_fma_clear_from(cc, (uint32_t)(cc->vtop - cc->values));
        }
        tape_cc_discard(cc, cc->vtop);
        cc->vtop -= 1;
    }
    return state;
}

// A binary operator arrives: what binds at least as tightly is applied, then it waits for its right operand.
// `operator_data`: the operator's data (1 for && and || a macro's body wrote, #3820).
static inline __attribute__((always_inline)) void tape_expr_binary(TapeCC* cc, uint32_t token, const uint32_t* operator_data)
{
    const uint32_t prec = tape_binary_precs[token];
#if BUSTER_TAPE_WALL
    // (The operator's token in the window: `operator_data` is its data's.)
    if (prec <= 5u)
    {
        BUSTER_TAPE_WALL_LOGICAL(cc, token, (uint32_t)(operator_data - cc->data));
    }
    else if (token == TAPE_EQ || token == TAPE_NE)
    {
        BUSTER_TAPE_WALL_EQUALITY(cc, (uint32_t)(operator_data - cc->data));
    }
#endif
    while (cc->otop->prec >= prec)
    {
        tape_cc_reduce(cc);
    }
    if (__builtin_expect(prec <= 5u, 0))
    {
        // && and ||: the left operand decides now whether the right one runs.
        BUSTER_TAPE_STREAM_LOGICAL(cc, token == TAPE_AMPAMP);
        tape_cc_spill_before_branch(cc);
        TapeValue* const a = cc->vtop;
        const uint32_t cls = tape_cc_decay_truth(cc, a);
        const bool is_and = token == TAPE_AMPAMP;
        BUSTER_TAPE_WALL_TRUTH(cc, cc->last);
        // The left operand's effect, for the value's (#3820); the right one's are its own.
        // The left operand's class and where the operator came from wait for a constant right operand (#3820).
        TapeOp op = { .kind = (uint8_t)(is_and ? TAPE_OP_ANDAND : TAPE_OP_OROR), .prec = (uint8_t)prec, .token = (uint8_t)token, .b = cc->last & (BUSTER_TAPE_LAST_EFFECT | BUSTER_TAPE_LAST_MUST_USE), .c = cls | (*operator_data != 0) * BUSTER_TAPE_LOGICAL_MACRO };
        const uint32_t left = cc->last;
        if (__builtin_expect((left & BUSTER_TAPE_LAST_PACKED) != 0, 0))
        {
            tape_cc_packed_operand(cc, 0);
        }
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
        {
            tape_cc_bail(cc, "a logical operator on a value that isn't scalar");
        }
        else if (a->kind == TAPE_VALUE_IMM)
        {
            if (__builtin_expect((left & (BUSTER_TAPE_LAST_ADDRESS | BUSTER_TAPE_LAST_CONSTANT_TRUTH)) != 0, 0))
            {
                // A constant operand clang knows the truth of by its shape, as tape_cc_to_flags asks (#3820).
                tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_POINTER_BOOL_CONVERSION | BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_CONSTANT_COMPARE | BUSTER_C_TAPE_QUIET_INT_IN_BOOL_CONTEXT, "a truth clang knows: an address, a conditional of nonzero constants, a shift of constants");
            }
            const bool truth = tape_cc_imm_truth(cc, a, cls);
            op.flags = (uint8_t)(BUSTER_TAPE_OP_CONSTANT | (truth ? BUSTER_TAPE_OP_TRUE : 0));
            if (truth != is_and)
            {
                tape_cc_dead_enter(cc);
            }
        }
        else
        {
            // (tape_cc_to_flags reads the operand's shape: `&x && y` is clang's -Wpointer-bool-conversion.)
            tape_cc_to_flags(cc, a, cls);
            op.a = is_and ? tape_cc_flags_branch_false(cc, a) : tape_cc_flags_branch_true(cc, a);
        }
        cc->last = 0;
        cc->vtop -= 1;
        tape_cc_push_op(cc, op);
    }
    else
    {
        if (cc->vtop->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, cc->vtop);
        }
        // The left operand's shape, and a sizeof numerator's queried type, wait for the right operand.
        const uint32_t sized = token == TAPE_SLASH && (cc->last & BUSTER_TAPE_LAST_SIZEOF_OBJECT) != 0 ? cc->last_sizeof_type : 0;
        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_BINARY, .prec = (uint8_t)prec, .token = (uint8_t)token, .a = cc->last, .b = sized });
    }
}

// `name`: the identifier the target is, where it is one alone (0 otherwise), which the -Wall variant marks set at the
// assignment's end (#4250).
static inline __attribute__((always_inline)) void tape_expr_assign(TapeCC* cc, uint32_t token, uint32_t name)
{
    // (The operator the name is the operand of, before the reductions: `*p = ` sets no name.)
    const uint32_t target = cc->otop->kind == TAPE_OP_UNARY || cc->otop->kind == TAPE_OP_CAST ? 0u : name;
    (void)target;
    while (cc->otop->prec > 2u)
    {
        tape_cc_reduce(cc);
    }
    tape_cc_const_place_check(cc, cc->vtop);
    if (__builtin_expect(((BUSTER_TAPE_KINDS_MEMORY >> cc->vtop->kind) & 1u) == 0, 0))
    {
        // A constant, a register's value or an address is no place: `-1 += 1` is clang's error, and no store may take
        // it for an object (#4678).
        tape_cc_bail(cc, "an assignment to something that isn't an object");
    }
    TapeOp op = { .kind = TAPE_OP_ASSIGN, .prec = 2, .token = (uint8_t)token };
    BUSTER_TAPE_WALL_ASSIGN_OP(cc, op, target);
    tape_cc_push_op(cc, op);
}

// A condition that is one of BUSTER_TAPE_CONDITIONAL_PRECEDENCE's operators (c_tape_types.c), `token`, unparenthesized,
// with a right operand clang may take for a truth (a comparison's, a logical operator's or a `!`'s value through
// parentheses, a _Bool, a pointer): clang's -Wparentheses or -Wbitwise-conditional-parentheses at the `?` (#4422), which
// leaves the unit to the full pipeline. The operator is the last of the condition's to apply, its right operand the value
// on top and TapeCC.last its shape. (A truth's shape is a little wider than clang's look: unary + and an assignment of
// one keep it, where clang is quiet. Such a unit leaves too.)
static __attribute__((noinline, cold)) void tape_cc_conditional_precedence(TapeCC* cc)
{
    const bool truth = BUSTER_TAPE_TRUTH(cc, cc->last, cc->vtop) != 0 || tape_cc_class(cc, cc->vtop->type) == TAPE_CLASS_PTR;
    if (truth)
    {
        tape_cc_bail_warning(cc, "a conditional's condition whose operator's precedence clang questions (-Wparentheses, -Wbitwise-conditional-parentheses)");
    }
}

// `?`: the condition decides which arm runs.
static __attribute__((noinline)) void tape_expr_question(TapeCC* cc)
{
    while (cc->otop->prec > 3u)
    {
        // The condition's own operator is the last to apply: the one below it is no part of the condition.
        const uint32_t at = (uint32_t)cc->otop->token - TAPE_STAR;
        if (__builtin_expect(cc->otop->kind == TAPE_OP_BINARY && cc->otop[-1].prec <= 3u && at < 16u && ((BUSTER_TAPE_CONDITIONAL_PRECEDENCE >> at) & 1u) != 0, 0))
        {
            tape_cc_conditional_precedence(cc);
        }
        tape_cc_reduce(cc);
    }
    if (__builtin_expect((cc->last & BUSTER_TAPE_LAST_PACKED) != 0, 0))
    {
        tape_cc_packed_operand(cc, 0);
    }
    BUSTER_TAPE_STREAM_QUESTION(cc);
    BUSTER_TAPE_WALL_TRUTH(cc, cc->last);
    tape_cc_spill_before_branch(cc);
    TapeValue* const c = cc->vtop;
    const uint32_t cls = tape_cc_decay_truth(cc, c);
    TapeOp op = { .kind = TAPE_OP_TERNARY, .prec = 0 };
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
    {
        tape_cc_bail(cc, "a conditional on a value that isn't scalar");
    }
    else if (c->kind == TAPE_VALUE_IMM)
    {
        if (__builtin_expect((cc->last & (BUSTER_TAPE_LAST_ADDRESS | BUSTER_TAPE_LAST_CONSTANT_TRUTH)) != 0, 0))
        {
            // A constant condition clang knows the truth of by its shape, as tape_cc_to_flags asks (#3820).
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_POINTER_BOOL_CONVERSION | BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_CONSTANT_COMPARE | BUSTER_C_TAPE_QUIET_INT_IN_BOOL_CONTEXT, "a truth clang knows: an address, a conditional of nonzero constants, a shift of constants");
        }
        const bool truth = tape_cc_imm_truth(cc, c, cls);
        op.flags = (uint8_t)(BUSTER_TAPE_OP_CONSTANT | (truth ? BUSTER_TAPE_OP_TRUE : 0));
        if (!truth)
        {
            tape_cc_dead_enter(cc);
        }
    }
    else
    {
        tape_cc_to_flags(cc, c, cls);
        op.a = tape_cc_flags_branch_false(cc, c);
    }
    cc->vtop -= 1;
    tape_cc_push_op(cc, op);
    cc->last = 0;
}

// A conditional's first arm, a float or a double, that #pragma clang fp eval_method promotes (#4248, tape_cc_fp_eval):
// converted to a double, in a vector register, or to a long double, an object whose address is in a register (as
// tape_expr_colon's own long double arm). The register, for the join.
static __attribute__((noinline, cold)) uint32_t tape_cc_arm_evaluated(TapeCC* cc, TapeValue* x, uint32_t cls)
{
    uint32_t reg = 0;
    if (tape_cc_fp_eval(cc) == TAPE_CLASS_F80)
    {
        tape_cc_convert(cc, x, cls, BUSTER_TAPE_T_LDOUBLE);
        tape_cc_f80_to_memory(cc, x);
        tape_cc_address(cc, x);
        tape_cc_to_reg(cc, x, TAPE_CLASS_PTR);
        x->type -= 1u;
        reg = x->reg;
    }
    else
    {
        tape_cc_convert(cc, x, cls, BUSTER_TAPE_T_DOUBLE);
        tape_cc_to_xmm(cc, x, TAPE_CLASS_F64);
        reg = x->reg;
    }
    return reg;
}

// `:`: a conditional's first arm ends, or the expression does (the colon is a label's or a case's).
static __attribute__((noinline)) TapeExprState tape_expr_colon(TapeCC* cc)
{
    while (cc->otop->prec != 0)
    {
        tape_cc_reduce(cc);
    }
    TapeExprState state = TAPE_EXPR_END;
    TapeOp* const op = cc->otop;
    if (op->kind == TAPE_OP_TERNARY)
    {
        if (__builtin_expect((cc->last & BUSTER_TAPE_LAST_PACKED) != 0, 0))
        {
            tape_cc_packed_operand(cc, 0);
        }
        state = TAPE_EXPR_OPERAND;
        BUSTER_TAPE_STREAM_COLON(cc);
        TapeValue* const x = cc->vtop;
        // Whether the first arm is a truth, for the value's shape (BUSTER_TAPE_TRUTH, #3820).
        const uint32_t first_truth = BUSTER_TAPE_TRUTH(cc, cc->last, x);
        if ((op->flags & BUSTER_TAPE_OP_CONSTANT) != 0)
        {
            if ((op->flags & BUSTER_TAPE_OP_TRUE) != 0)
            {
                // The first arm stays as the value; the second's code isn't kept. A condition can't wait there.
                if (x->kind == TAPE_VALUE_FLAGS)
                {
                    tape_cc_flags_to_reg(cc, x);
                }
                tape_cc_dead_enter(cc);
            }
            else
            {
                // The first arm's code isn't kept; its type is, for the result's, and whether it is a nonzero integer
                // constant (with the second a truth clang knows, #3820).
                const uint32_t cls = tape_cc_decay(cc, x);
                op->b = x->type;
                op->c = cls | (x->kind == TAPE_VALUE_IMM && x->imm == 0 ? 0x100u : 0u) |
                        (x->kind == TAPE_VALUE_IMM && x->imm != 0 && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) ? 0x200u : 0u) |
                        (uint32_t)tape_cc_fraction_arm(cc, x, cls) << 19;
                if (__builtin_expect(cc->const_ice != 0, 0))
                {
                    tape_cc_const_skipped(cc, x);
                }
                if (__builtin_expect(x->kind == TAPE_VALUE_IMM, 0) && tape_cc_skipped_width_arm(cc, x, cc->last))
                {
                    tape_cc_bail_warning(cc, "a constant conditional's skipped arm as wide as a narrower signed type (-Wconstant-conversion)");
                }
                tape_cc_discard(cc, x);
                cc->vtop -= 1;
                tape_cc_dead_leave(cc);
            }
        }
        else
        {
            // The first arm's value into the register the result will have; a jump over the second arm.
            if (__builtin_expect(tape_cc_stack_arm(cc, x), 0))
            {
                cc->stack_arm = true;
            }
            if (__builtin_expect(x->kind == TAPE_VALUE_GLOBAL, 0) && x->sym == cc->compiled->section_syms[TAPE_SECTION_STRINGS])
            {
                tape_cc_format_arm(cc, x, op);
            }
            const uint32_t cls = tape_cc_decay(cc, x);
            // Its constant's summary, for the result's conversions (#3820).
            const uint32_t arms = __builtin_expect(BUSTER_TAPE_CONVERSION_SUSPECT(x, cls, TAPE_CLASS_VOID, 0u), 0) ? tape_cc_arm_summary(cc, x, cls) : 0u;
            uint32_t result_class = cls;
            uint32_t reg = 0;
            if (cls == TAPE_CLASS_VOID)
            {
                tape_cc_discard(cc, x);
                x->kind = TAPE_VALUE_VOID;
            }
            else if (cls == TAPE_CLASS_RECORD)
            {
                tape_cc_address(cc, x);
                tape_cc_to_reg(cc, x, TAPE_CLASS_PTR);
                x->type -= 1u;
                reg = x->reg;
            }
            else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
            {
                result_class = tape_class_promote(cls);
                if (x->kind == TAPE_VALUE_IMM)
                {
                    // All 64 bits, so that the value serves whatever the result's width turns out to be.
                    reg = tape_cc_gp_alloc(cc);
                    tape_x_mov_ri(cc, reg, x->imm, false);
                    x->kind = TAPE_VALUE_REG;
                    x->reg = (uint8_t)reg;
                    x->flags = 0;
                    op->flags |= (uint8_t)(BUSTER_TAPE_OP_IMM_ARM | (x->imm == 0 ? BUSTER_TAPE_OP_NULL_ARM : 0) | (x->imm != (int64_t)(uint32_t)x->imm ? BUSTER_TAPE_OP_HIGH_ARM : 0));
                }
                else
                {
                    tape_cc_arith_reg(cc, x, cls, result_class);
                    if (x->flags != 0)
                    {
                        tape_cc_clean(cc, x, result_class);
                    }
                    reg = x->reg;
                }
            }
            else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
            {
                if (__builtin_expect(tape_cc_fp_eval(cc) > cls, 0))
                {
                    reg = tape_cc_arm_evaluated(cc, x, cls);
                    result_class = tape_cc_fp_eval(cc);
                }
                else
                {
                    tape_cc_to_xmm(cc, x, cls);
                    reg = x->reg;
                }
            }
            else if (cls == TAPE_CLASS_F80 || tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX))
            {
                // A long double or complex arm is an object: its address in the register, as a record's.
                if (cls == TAPE_CLASS_F80)
                {
                    tape_cc_f80_to_memory(cc, x);
                }
                tape_cc_address(cc, x);
                tape_cc_to_reg(cc, x, TAPE_CLASS_PTR);
                x->type -= 1u;
                reg = x->reg;
            }
            else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128) || cls == TAPE_CLASS_F128)
            {
                // So is a 128-bit one, and a __float128 (#4246).
                tape_cc_wide_to_memory(cc, x);
                tape_cc_address(cc, x);
                tape_cc_to_reg(cc, x, TAPE_CLASS_PTR);
                x->type -= 1u;
                reg = x->reg;
            }
            else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128))
            {
                // A 128-bit arm is an object too (#4252, c_builtin.c's overflow folds): its 16 bytes, a temporary's
                // where it was a register or a constant, by their address.
                tape_cc_wide_to_memory(cc, x);
                tape_cc_address(cc, x);
                tape_cc_to_reg(cc, x, TAPE_CLASS_PTR);
                x->type -= 1u;
                reg = x->reg;
            }
            else
            {
                tape_cc_bail(cc, "a conditional whose arm's type the path doesn't join");
            }
            op->c = reg | (result_class << 8) | (arms << 24);
            op->b = tape_cc_jump(cc, 0);
            tape_cc_patch_chain(cc, op->a, tape_cc_here(cc));
            // On the second arm's path the register holds nothing: it is free for that arm's code, and the first
            // arm's value is no value of the expression there (no eviction moves it, no call spills it). The join
            // puts the second arm's value in the register and takes it back.
            tape_cc_release(cc, x);
            x->kind = TAPE_VALUE_VOID;
        }
        op->prec = 3;
        op->flags |= BUSTER_TAPE_OP_ELSE;
        // The first arm's effect, whether it is a truth and whether clang knows its truth (bit 18, #4730) beside what
        // op->c holds, for the value's (#3820); the second arm's are its own.
        op->c |= ((cc->last & BUSTER_TAPE_LAST_EFFECT) << 16) | (first_truth << 17) | ((uint32_t)((cc->last & BUSTER_TAPE_LAST_CONSTANT_TRUTH) != 0) << 18) |
                 ((uint32_t)((cc->last & BUSTER_TAPE_LAST_MUST_USE) != 0) << 20);
        // (And, in the -Wall variant, whether it is a <<, which the value's conversion to _Bool asks about, #4731: bit 21.)
        op->c |= (uint32_t)((cc->last & BUSTER_TAPE_LAST_WALL_SHIFT) != 0) << 21;
        cc->last = 0;
    }
    return state;
}

// Clang's -Warray-bounds for a constant subscript of an array, which the full pipeline gives (check_common_own, #4109):
// the unit leaves where the subscript is diagnosed (tape_cc_diagnosed) and its index is before the array's start or
// past its end. One past the end is an address, and stays, only as `&`'s operand through parentheses (`&a[3]`,
// `&(a)[3]`, and `&a[3].x` or `&m[2][0]`, whose suffixes come after this subscript closes). The array is the operand
// that has the array type, so `4[a]` counts. A brace's element is checked by neither: one whose subscript is its
// whole value, through `&`, `*`, casts and a conditional's second arm, as the token after the `]` (`follow`) ends the
// element (check_common_brace_element). Wider than clang elsewhere, so that the path never misses one: the full
// pipeline decides an array member that is a flexible array member's emulation (a record's last, whose literal bound
// the path can't tell from a macro's, or a union's of one element) and the other operands it doesn't check (a cast's
// or a condition's outside a brace).
static __attribute__((noinline, cold)) void tape_cc_bounds_check(TapeCC* cc, const TapeValue* array, const TapeValue* index, uint32_t follow)
{
    const TapeType* const type = cc->types + (array->type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint64_t value = (uint64_t)index->imm;
    if ((type->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0 && type->count != 0 && value >= type->count && tape_cc_diagnosed(cc) &&
        tape_class_in(tape_cc_class(cc, index->type), BUSTER_TAPE_CLASSES_INTEGER))
    {
        const TapeOp* op = cc->otop;
        while (op > cc->ops && op->kind == TAPE_OP_PAREN && op->token == 0)
        {
            op -= 1;
        }
        const bool address = op->kind == TAPE_OP_UNARY && op->token == TAPE_AMP;
        const TapeOp* root = cc->otop;
        while (root > cc->ops && ((root->kind == TAPE_OP_UNARY && (root->token == TAPE_AMP || root->token == TAPE_STAR)) || root->kind == TAPE_OP_CAST ||
                                  (root->kind == TAPE_OP_TERNARY && (root->flags & BUSTER_TAPE_OP_ELSE) != 0)))
        {
            root -= 1;
        }
        const bool element = root == cc->brace_base && (follow == TAPE_COMMA || follow == TAPE_RBRACE);
        if ((value != type->count || !address) && !element)
        {
            tape_cc_bail_warning(cc, "a constant subscript outside its array (-Warray-bounds)");
        }
    }
}

// Clang's -Warray-bounds for a constant subscript of a pointer, or of an array without a bound the check reads (an
// incomplete, a zero-length one, a flexible array member's emulation), which the full pipeline gives
// (check_common_bounds_unbounded, #4461): the next element's end past the 64-bit address space, where the index is
// unsigned or not negative. tape_cc_index calls it where (index + 1) * size passes 64 bits, the index's `cls` before a
// 128-bit one's narrowing (`wide`), whose value past 64 bits left already. Wider than clang, as tape_cc_bounds_check
// is: the full pipeline decides the operands it doesn't check (a cast's, a condition's, an initializer list's) and a
// cast's array base, whose bound it scales.
static __attribute__((noinline, cold)) void tape_cc_bounds_pointer(TapeCC* cc, const TapeValue* index, uint32_t cls, bool wide, uint64_t size)
{
    const uint32_t bits = tape_class_sizes[cls] * 8u;
    const uint64_t value = (uint64_t)index->imm & (bits < 64u && !wide ? (UINT64_C(1) << bits) - 1u : UINT64_MAX);
    const bool negative = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) && index->imm < 0;
    const unsigned __int128 next = wide ? (unsigned __int128)value + 1u : (unsigned __int128)(uint64_t)(value + 1u);
    if (!negative && ((next * size) >> 64) != 0 && tape_cc_diagnosed(cc))
    {
        tape_cc_bail_warning(cc, "a constant subscript past a pointer's last possible element (-Warray-bounds)");
    }
}

// `]`: the subscript closes. `follow` is the token after it.
static inline __attribute__((always_inline)) TapeExprState tape_expr_close_index(TapeCC* cc, uint32_t follow)
{
    while (cc->otop->prec != 0)
    {
        tape_cc_reduce(cc);
    }
    TapeExprState state = TAPE_EXPR_END;
    if (cc->otop->kind == TAPE_OP_INDEX)
    {
        if (__builtin_expect(((cc->otop->a | cc->last) & BUSTER_TAPE_LAST_PACKED) != 0, 0))
        {
            tape_cc_packed_operand(cc, 0);
        }
        cc->otop -= 1;
        BUSTER_TAPE_STREAM_INDEX(cc);
        BUSTER_TAPE_WALL_INDEX(cc, cc->vtop - 1, cc->vtop);
        tape_cc_index(cc, cc->vtop - 1, cc->vtop, follow);
        cc->vtop -= 1;
        // The element is an operand of no operation of its own (#3820).
        cc->last = 0;
        state = TAPE_EXPR_OPERATOR;
    }
    else if (__builtin_expect(cc->otop->kind == TAPE_OP_PAREN && cc->otop->token == TAPE_KW_SIZEOF, 0))
    {
        state = TAPE_EXPR_SPECIAL_CLOSE;
    }
    return state;
}

// ---------------------------------------------------------------------------------------------------------------------
// Operands that aren't a name or a small constant.

static bool tape_cc_same_literal(const TapeSectionBytes* section, TapeLiteralSlot slot, const uint8_t* bytes, uint32_t length, uint32_t size_tag)
{
    return slot.size_tag == size_tag && memcmp(section->bytes + slot.offset, bytes, length) == 0;
}

// Return a literal's offset in the object. A hash collision can only evict a hint: the length and all the decoded
// bytes, including any embedded NULs, must match before an earlier location may be used. A static array initializer
// borrows the end of the section as scratch and releases it again, so its bytes never enter this table.
static uint32_t tape_cc_store_literal(TapeCC* cc, const uint8_t* bytes, uint32_t length, bool persistent)
{
    // An embedded NUL would be split by a merging linker (#4849): the unit's strings section then carries no
    // merge flags (c_tape_elf.c), as the full pipeline writes such a literal unmerged.
    if (memchr(bytes, 0, length) != NULL)
    {
        cc->compiled->strings_unmerged = true;
    }
    TapeSectionBytes* const section = cc->compiled->sections + TAPE_SECTION_STRINGS;
    const uint32_t size = length + 1u;
    uint32_t offset = (uint32_t)section->used;
    uint32_t size_tag = size;
    TapeLiteralSlot* set = NULL;
    if (persistent && size <= section->capacity)
    {
        __m128i key = tape_ident_fold(tape_ident_first32(bytes, length));
        if (length > 32u)
        {
            const __m256i last = _mm256_loadu_si256((const __m256i*)(bytes + length - 32u));
            key = _mm_xor_si128(key, tape_ident_fold(last));
        }
        const uint32_t hash = tape_ident_hash(key, length);
        // Equal-length literals often share a set. Reject most of them before reading the earlier object's bytes.
        size_tag |= hash << 29;
        set = cc->literal_sets[(hash * UINT32_C(0x9e3779b1)) >> (32u - BUSTER_TAPE_LITERAL_SET_BITS)];
    }
    if (set != NULL && tape_cc_same_literal(section, set[0], bytes, length, size_tag))
    {
        offset = set[0].offset;
    }
    else if (set != NULL && tape_cc_same_literal(section, set[1], bytes, length, size_tag))
    {
        offset = set[1].offset;
    }
    else if (section->used + size <= section->capacity)
    {
        if (bytes != section->bytes + offset)
        {
            memcpy(section->bytes + offset, bytes, length);
        }
        section->bytes[offset + length] = 0;
        section->used += size;
        if (set != NULL)
        {
            set[1] = set[0];
            set[0] = (TapeLiteralSlot){ .offset = offset, .size_tag = size_tag };
        }
    }
    else
    {
        tape_cc_bail(cc, "the string section is full");
    }
    return offset;
}

// One token can be looked up directly in the front's decoded bytes. Assemble adjacent tokens at the end of the
// section first. Only a new literal advances the section past that temporary concatenation.
static void tape_cc_string_operand(TapeCC* cc, TapeValue* out, bool persistent)
{
    const TapeString* const first = cc->tape->strings + cc->data[cc->pos];
    if (__builtin_expect(first->prefix != 0, 0))
    {
        if (first->prefix != 'L' || tape_cc_peek(cc, 1) == TAPE_STRING)
        {
            tape_cc_bail(cc, "a wide string literal");
            *out = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
        }
        else
        {
            // Wide string literal L"..." (wchar_t code units in .rodata, aligned to their width: 4 bytes,
            // 2 under -fshort-wchar (#4251)).
            const uint32_t unit = cc->request->short_wchar ? 2u : 4u;
            TapeSectionBytes* const ro = cc->compiled->sections + TAPE_SECTION_RODATA;
            const uint32_t align_used = (ro->used + unit - 1u) & ~(unit - 1u);
            const uint32_t total = first->length + unit;
            if (align_used + total > ro->capacity)
            {
                tape_cc_bail(cc, ".rodata is full");
                *out = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
            }
            else
            {
                if (align_used > ro->used)
                {
                    memset(ro->bytes + ro->used, 0, align_used - ro->used);
                }
                if (first->length != 0)
                {
                    memcpy(ro->bytes + align_used, cc->tape->string_bytes + first->offset, first->length);
                }
                memset(ro->bytes + align_used + first->length, 0, unit);
                ro->used = align_used + total;
                const uint32_t type = tape_cc_array_of(cc, cc->request->short_wchar ? BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT) : BUSTER_TAPE_T_INT,
                                                       (uint64_t)(first->length / unit) + 1u, false);
                *out = (TapeValue){ .type = type, .kind = TAPE_VALUE_GLOBAL, .disp = (int32_t)align_used, .sym = cc->compiled->section_syms[TAPE_SECTION_RODATA] };
            }
            cc->pos += 1;
        }
    }
    else
    {
        TapeSectionBytes* const section = cc->compiled->sections + TAPE_SECTION_STRINGS;
        uint8_t* const joined = section->bytes + section->used;
        const uint8_t* bytes = joined;
        uint32_t length = 0;
        uint32_t flags = 0;
        const bool adjacent = tape_cc_peek(cc, 1) == TAPE_STRING;
        do
        {
            const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
            const uint8_t* const text = cc->tape->string_bytes + string->offset;
            flags |= string->flags;
            if (string->prefix != 0)
            {
                tape_cc_bail(cc, "a wide string literal");
            }
            else if (!adjacent)
            {
                bytes = text;
                length = string->length;
            }
            else if (section->used + length + string->length + 1u > section->capacity)
            {
                tape_cc_bail(cc, "the string section is full");
            }
            else
            {
                memcpy(joined + length, text, string->length);
                length += string->length;
            }
            cc->pos += 1;
        } while (adjacent && cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_STRING);
        const uint32_t offset = cc->bail == NULL ? tape_cc_store_literal(cc, bytes, length, persistent) : 0;
        const uint32_t type = tape_cc_array_of(cc, tape_cc_string_element(cc, flags), (uint64_t)length + 1u, false);
        *out = (TapeValue){ .type = type, .kind = TAPE_VALUE_GLOBAL, .disp = (int32_t)offset, .sym = cc->compiled->section_syms[TAPE_SECTION_STRINGS] };
    }
}

// The defining reader out of line, for a type name that starts with a record's or an enum's definition. (It reads
// members' declarators and their constants, which read no expression-level type name: no cycle.)
static __attribute__((noinline, cold)) void tape_cc_type_name_defining(TapeCC* cc, TapeSpec* spec)
{
    if (!tape_cc_specifiers(cc, spec) || spec->storage != TAPE_STORAGE_NONE || (spec->flags & BUSTER_TAPE_SPEC_THREAD) != 0)
    {
        tape_cc_bail(cc, "a type name the path doesn't read (a storage class in it)");
    }
}

// An attribute a type doesn't take among a type name's specifiers or in its declarator (`int (__attribute__((x)) *)(void)`):
// clang's -Wignored-attributes there, a warning -w turns off (#3820). The attribute's reader marks it as it reads the
// name (BUSTER_TAPE_ATTR_DECLARATION), so nothing is read again: the window may have moved on since the type name
// began. (A parameter's lists in the declarator are the parameter's declaration's, which no declarator's parameters'
// are looked at for.)
static __attribute__((noinline, cold)) void tape_cc_type_name_attributes(TapeCC* cc)
{
    tape_cc_bail_warning(cc, "a declaration's attribute in a type name (-Wignored-attributes)");
}

// A type name at the current token, to its end: specifiers and an abstract declarator. One that starts with a
// record's or an enum's definition (musl's bit casts, `((union { float f; uint32_t i; }){ x }).i`) defines it; the
// type is the scope's from there on, as a declaration's would be.
static uint32_t tape_cc_type_name(TapeCC* cc)
{
    TapeSpec spec;
    // (Most type names are one specifier, which the single reader takes before any of this is looked at.)
    if (!tape_cc_specifiers_single(cc, &spec))
    {
        const uint32_t keyword = tape_cc_peek(cc, 0);
        if ((keyword == TAPE_KW_STRUCT || keyword == TAPE_KW_UNION || keyword == TAPE_KW_ENUM) &&
            (tape_cc_peek(cc, 1) == TAPE_LBRACE || (tape_cc_peek(cc, 1) == TAPE_IDENT && tape_cc_peek(cc, 2) == TAPE_LBRACE)))
        {
            tape_cc_type_name_defining(cc, &spec);
        }
        else if (!tape_cc_specifiers_list(cc, &spec))
        {
            // No specifier at all, `_Generic(1, :0)`: clang's "expected a type" (#4709).
            tape_cc_bail(cc, "a type name without a specifier");
        }
        // An attribute among its specifiers that a type doesn't take (#3820). The single reader takes none.
        if (__builtin_expect((spec.attributes.flags & BUSTER_TAPE_ATTR_DECLARATION) != 0, 0))
        {
            tape_cc_type_name_attributes(cc);
        }
    }
    // A storage class (the single reader takes `static T` and `extern T`), _Thread_local, a function specifier or
    // _Alignas in a type name (a _Generic association's, offsetof's, va_arg's): clang's error, _Alignas's a warning
    // (#4711).
    if (__builtin_expect(((uint32_t)spec.storage | (spec.flags & (BUSTER_TAPE_SPEC_THREAD | BUSTER_TAPE_SPEC_INLINE)) |
                          (spec.attributes.flags & (BUSTER_TAPE_ATTR_NORETURN_SPEC | BUSTER_TAPE_ATTR_ALIGNAS))) != 0, 0))
    {
        tape_cc_bail(cc, "a storage class, a function specifier or _Alignas in a type name");
    }
    TapeDeclarator declarator;
    tape_cc_declarator(cc, spec.type, &declarator);
    if (declarator.name != 0)
    {
        tape_cc_bail(cc, "a name inside a type name");
    }
    if (__builtin_expect((declarator.attributes.flags & BUSTER_TAPE_ATTR_DECLARATION) != 0, 0))
    {
        tape_cc_type_name_attributes(cc);
    }
#if BUSTER_TAPE_DWARF
    cc->dwarf->type_name_dtype = declarator.dtype;
#endif
    return declarator.type;
}

// A function's name as a string literal's array in .rodata.str1.1: __func__'s, the name of the function being compiled
// (tape_cc_function's caller leaves it in pending_name), and __PRETTY_FUNCTION__'s, its signature (c_tape_pretty.c).
static __attribute__((noinline, cold)) void tape_cc_name_operand(TapeCC* cc, const char* text, uint32_t length, TapeValue* out)
{
    TapeCompiled* const compiled = cc->compiled;
    TapeSectionBytes* const section = compiled->sections + TAPE_SECTION_STRINGS;
    const uint64_t start = section->used;
    if (start + length + 1u > section->capacity)
    {
        tape_cc_bail(cc, "the string section is full");
        *out = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    }
    else
    {
        memcpy(section->bytes + start, text, length);
        section->bytes[start + length] = 0;
        section->used = start + length + 1u;
        const uint32_t type = tape_cc_array_of(cc, BUSTER_TAPE_T_CHAR | BUSTER_TAPE_TYPE_CONST, (uint64_t)length + 1u, false);
        *out = (TapeValue){ .type = type, .kind = TAPE_VALUE_GLOBAL, .disp = (int32_t)start, .sym = compiled->section_syms[TAPE_SECTION_STRINGS] };
    }
}

// __PRETTY_FUNCTION__'s signature, spelled from the definition's tokens (#4345).
#include "buster/compiler/c_tape_pretty.c"
#include "buster/compiler/c_tape_dump.c"

// A thread-local object's binding made its address. Without -fPIC: its offset from the thread pointer, from the GOT
// (initial-exec, which a linker relaxes to the offset itself in an executable), plus the thread pointer. With -fPIC or
// -fpic (#4702): general-dynamic, clang's and the full pipeline's, the sequence a linker relaxes in an executable:
// `data16 lea x@tlsgd(%rip), %rdi` and `data16 data16 rex.W call __tls_get_addr@PLT`, the expression's live registers
// saved around the call as for libgcc's helpers. Initial-exec would mark a library's TLS static (DF_STATIC_TLS), which
// glibc's dlopen refuses once it doesn't fit the static block's surplus.
static __attribute__((noinline, cold)) void tape_cc_tls_dynamic(TapeCC* cc, TapeValue* v)
{
    if (BUSTER_TAPE_STREAM)
    {
        tape_cc_bail(cc, "a thread-local object under -fPIC, whose call the typed stream doesn't carry");
    }
    else
    {
        int32_t saves[32];
        const uint32_t live = tape_cc_wide_save(cc, saves);
        uint8_t* const p = cc->cp;
        static const uint8_t lea[4] = { 0x66, 0x48, 0x8d, 0x3d };
        memcpy(p, lea, 4);
        memset(p + 4, 0, 4);
        p[8] = 0x66;
        p[9] = 0x66;
        p[10] = 0x48;
        cc->cp = p + 11;
        if (cc->dead == 0)
        {
            tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, (uint64_t)(p + 4 - cc->text), v->sym, -4, R_X86_64_TLSGD);
        }
        tape_cc_wide_call(cc, TAPE_TLS_GET_ADDR);
        // (The address in rax, kept in a register no saved value had.)
        const uint32_t reg = tape_cc_gp_alloc(cc);
        if (reg != TAPE_RAX)
        {
            tape_x_rr(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RAX, reg);
        }
        tape_cc_wide_call_end(cc, live, saves);
        v->kind = TAPE_VALUE_IND;
        v->reg = (uint8_t)reg;
        v->index = 0;
        v->disp = 0;
        v->sym = 0;
    }
}

// A thread-local's local-exec address (#4907): the thread pointer plus its TP offset (the absolute TPOFF32
// form the writer computes), in a register.
static __attribute__((noinline, cold)) void tape_cc_tls_local(TapeCC* cc, TapeValue* v)
{
    const uint32_t reg = tape_cc_gp_alloc(cc);
    uint8_t* const p = cc->cp;
    p[0] = 0x64;
    p[1] = (uint8_t)(0x48u | ((reg >> 3) << 2));
    p[2] = 0x8b;
    p[3] = (uint8_t)(((reg & 7u) << 3) | 4u);
    p[4] = 0x25;
    memset(p + 5, 0, 4);
    // `add r64, imm32` in ModRM form (81 /0): the accumulator form (05) names only rax, REX.B ignored there.
    p[9] = (uint8_t)(0x48u | (reg >> 3));
    p[10] = 0x81;
    p[11] = (uint8_t)(0xc0u | (reg & 7u));
    memset(p + 12, 0, 4);
    cc->cp = p + 16;
    if (cc->dead == 0)
    {
        tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, (uint64_t)(p + 12 - cc->text), v->sym, 0, R_X86_64_TPOFF32);
    }
    v->kind = TAPE_VALUE_IND;
    v->reg = (uint8_t)reg;
    v->index = 0;
    v->disp = 0;
    v->sym = 0;
}

static __attribute__((noinline, cold)) void tape_cc_tls_address(TapeCC* cc, TapeValue* v)
{
    // Its tls_model (#4907), in the symbol's tls byte (1 where none was written): initial-exec takes the GOT
    // path below even in a library, local-exec the TP-offset lea; the rest keep today's choice.
    const uint8_t model = v->sym < cc->compiled->sym_count ? cc->compiled->syms[v->sym].tls : 1;
    if (cc->constant != 0)
    {
        tape_cc_bail(cc, "a thread-local object's address where a constant is needed");
    }
    else if (model == 4)
    {
        tape_cc_tls_local(cc, v);
    }
    else if (cc->library && model != 3)
    {
        tape_cc_tls_dynamic(cc, v);
    }
    else
    {
        const uint32_t reg = tape_cc_gp_alloc(cc);
        tape_x_global(cc, 0x8b | BUSTER_TAPE_X_W, reg, v->sym, -4, R_X86_64_GOTTPOFF);
        uint8_t* const p = cc->cp;
        p[0] = 0x64;
        p[1] = (uint8_t)(0x48u | ((reg >> 3) << 2));
        p[2] = 0x03;
        p[3] = (uint8_t)(((reg & 7u) << 3) | 4u);
        p[4] = 0x25;
        memset(p + 5, 0, 4);
        cc->cp = p + 9;
        v->kind = TAPE_VALUE_IND;
        v->reg = (uint8_t)reg;
        v->index = 0;
        v->disp = 0;
        v->sym = 0;
    }
}

static __attribute__((noinline)) void tape_cc_operand_ident_slow(TapeCC* cc, TapeValue* v, uint32_t ident, bool called);
static __attribute__((noinline, cold)) void tape_cc_defer_ensure(TapeCC* cc);
static __attribute__((noinline, cold)) uint32_t tape_cc_find_raw_func(const TapeCC* cc, uint32_t ident);
static __attribute__((noinline, cold)) void tape_cc_materialize_raw_func(TapeCC* cc, uint32_t name_id, uint32_t rf_idx);

// GNU's offsetof with an index that is a name (tape_cc_offsetof): the name's value as a long, times its element's
// size, plus the rest of the offset, in `v`'s place.
static __attribute__((noinline, cold)) void tape_cc_offsetof_variable(TapeCC* cc, TapeValue* v, uint32_t ident, uint64_t scale, int64_t offset)
{
    BUSTER_TAPE_WALL_USE(cc, ident, BUSTER_TAPE_WALL_USE_READ);
    *v = cc->bindings[ident];
    if (v->kind != TAPE_VALUE_IMM && v->kind != TAPE_VALUE_LOCAL && v->kind != TAPE_VALUE_GLOBAL)
    {
        tape_cc_operand_ident_slow(cc, v, ident, false);
    }
    const uint32_t cls = tape_cc_decay(cc, v);
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
    {
        tape_cc_bail(cc, "an index in offsetof that isn't an integer");
    }
    else
    {
        tape_cc_convert(cc, v, cls, BUSTER_TAPE_T_LONG);
        TapeValue* const factor = v + 1;
        *factor = (TapeValue){ .type = BUSTER_TAPE_T_LONG, .kind = TAPE_VALUE_IMM, .imm = (int64_t)scale };
        cc->vtop = factor;
        tape_cc_binary(cc, TAPE_STAR, v, factor);
        *factor = (TapeValue){ .type = BUSTER_TAPE_T_LONG, .kind = TAPE_VALUE_IMM, .imm = offset };
        tape_cc_binary(cc, TAPE_PLUS, v, factor);
        cc->vtop = v;
        v->type = BUSTER_TAPE_T_ULONG;
    }
}

// A name an __auto_type declaration declares, named while its initializer is read ahead (c_tape_typeof.c's
// tape_cc_auto_type_mark): the newest mark's is its own initializer's (clang's error: the name isn't the object's until
// its declarator ends), an older one's an enclosing declarator's, whose initializer this use is nested in (the name
// isn't the object's there either). An earlier declarator's is dead-bound once deduced, so it never resolves here.
static __attribute__((noinline, cold)) void tape_cc_auto_type_named(TapeCC* cc, TapeValue* v)
{
    const bool own = (uint64_t)(v->imm - BUSTER_TAPE_AUTO_TYPE_MARK) + 1u == cc->auto_type_marked;
    tape_cc_bail(cc, own ? "an __auto_type object named in its own initializer" : "an __auto_type initializer naming an earlier declarator's object");
    *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
}

// An identifier `ident` whose binding isn't a constant, a local or a global of this module. `called`: its `(` follows.
static __attribute__((noinline)) void tape_cc_operand_ident_slow(TapeCC* cc, TapeValue* v, uint32_t ident, bool called)
{
    // An operand comes after an operator's push, which bounds the stack (tape_cc_push_op): `v` is at most the limit,
    // inside the stack, and is kept, so that the operators waiting under it each still find their operands (#4485).
    if (v >= cc->values + BUSTER_TAPE_VALUE_STACK - 8u)
    {
        tape_cc_bail(cc, "an expression with too many operands for the path");
    }
    switch (v->kind)
    {
        case TAPE_VALUE_IMM:
        case TAPE_VALUE_LOCAL:
        case TAPE_VALUE_GLOBAL:
        case TAPE_VALUE_IND_SLOT:    // a local aligned past the frame's (tape_cc_overaligned_local)
            break;
        case TAPE_VALUE_BUILTIN:
            // A builtin has no register: its reg and index keep the underaligned member accesses so far, which an
            // atomic one compares after its arguments (tape_cc_atomic_operand).
            v->reg = (uint8_t)cc->underaligned_members;
            v->index = (uint8_t)(cc->underaligned_members >> 8);
            if (v->imm == TAPE_BUILTIN_ASSUME || v->imm == TAPE_BUILTIN_EXPECT)
            {
                tape_cc_hint_name(cc, v, called);
            }
            break;
        case TAPE_VALUE_GLOBAL_GOT:
            if (cc->constant != 0)
            {
                v->kind = TAPE_VALUE_GLOBAL;
            }
            else
            {
                // Its address from the GOT, in a register: the object is then indirect.
                const uint32_t reg = tape_cc_gp_alloc(cc);
                tape_x_global(cc, 0x8b | BUSTER_TAPE_X_W, reg, v->sym, -4, R_X86_64_REX_GOTPCRELX);
                v->kind = TAPE_VALUE_IND;
                v->reg = (uint8_t)reg;
                v->index = 0;
                // (The object keeps its symbol, which an IND doesn't read: whether `&x` of it may be null, a weak
                // symbol's, and whether two operands are one object, #3820.)
            }
            break;
        case TAPE_VALUE_TLS:
            tape_cc_tls_address(cc, v);
            break;
        case TAPE_VALUE_NONE:
            if (__builtin_expect((uint64_t)(v->imm - BUSTER_TAPE_AUTO_TYPE_MARK) < BUSTER_TAPE_AUTO_TYPE_MARKS, 0))
            {
                tape_cc_auto_type_named(cc, v);
            }
            else if (tape_cc_resolve_builtin(cc, ident))
            {
                *v = cc->bindings[ident];
                v->reg = (uint8_t)cc->underaligned_members;
                v->index = (uint8_t)(cc->underaligned_members >> 8);
                if (v->imm == TAPE_BUILTIN_ASSUME || v->imm == TAPE_BUILTIN_EXPECT)
                {
                    tape_cc_hint_name(cc, v, called);
                }
            }
            else if (cc->raw_funcs_visible != 0)
            {
                const uint32_t rf_idx = tape_cc_find_raw_func(cc, ident);
                if (rf_idx != UINT32_MAX)
                {
                    tape_cc_materialize_raw_func(cc, ident, rf_idx);
                    *v = cc->bindings[ident];
                }
                else
                {
                    if (cc->deferred == NULL)
                    {
                        // Direct __builtin_ia32_* call from a unit that included intrinsic headers whose wrappers stayed raw.
                        tape_cc_defer_ensure(cc);
                        *v = cc->bindings[ident];
                    }
                    if (v->kind == TAPE_VALUE_NONE)
                    {
                        tape_cc_builtin_late(cc, v, ident, called);
                    }
                }
            }
            else
            {
                // A builtin's, bound now (c_tape_builtins.c), or the unit leaves.
                tape_cc_builtin_late(cc, v, ident, called);
            }
            break;
        case TAPE_VALUE_DEPRECATED:
            tape_cc_bail(cc, "a deprecated typedef's name (-Wdeprecated-declarations)");
            *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
            break;
        default:
            tape_cc_bail(cc, "a type's name where an expression is expected");
            *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
            break;
    }
}

static TapeLabel* tape_cc_label(TapeCC* cc, uint32_t ident);

// A number of a type from long double on (tape_cc_number_operand's rare branch, #4801): a long double's constant, a
// __float128's (GNU's q suffix), an imaginary constant (GNU's i suffix, tape_cc_imaginary_literal), or a _Float16's, a
// type the path doesn't have, which leaves.
static __attribute__((noinline, cold)) TapeValue tape_cc_number_rare(TapeCC* cc, const TapeNumber* number)
{
    TapeValue value = { .type = BUSTER_TAPE_T_LDOUBLE, .kind = TAPE_VALUE_IMM };
    if (number->type == TAPE_NUMBER_LDOUBLE)
    {
        value.imm = tape_cc_f80_literal(cc, number);
    }
    else if (number->type == TAPE_NUMBER_FLOAT128)
    {
        tape_cc_f128_literal(cc, number, &value);
    }
    else if (number->type >= TAPE_NUMBER_IFLOAT)
    {
        tape_cc_imaginary_literal(cc, number, &value);
    }
    else
    {
        tape_cc_bail(cc, "a _Float16 constant, a type the path doesn't have");
        value.type = BUSTER_TAPE_T_INT;
    }
    return value;
}

// A number's value as an operand: a constant of the number's type. (The table holds the types to double's; the rest are
// tape_cc_number_rare's.)
static inline TapeValue tape_cc_number_operand(TapeCC* cc, const TapeNumber* number)
{
    static const uint32_t types[TAPE_NUMBER_LDOUBLE] = { BUSTER_TAPE_T_INT, BUSTER_TAPE_T_UINT, BUSTER_TAPE_T_LONG, BUSTER_TAPE_T_ULONG, BUSTER_TAPE_T_LLONG,
                                                         BUSTER_TAPE_T_ULLONG, BUSTER_TAPE_T_FLOAT, BUSTER_TAPE_T_DOUBLE };
    TapeValue value;
    if (__builtin_expect(number->type >= TAPE_NUMBER_LDOUBLE, 0))
    {
        value = tape_cc_number_rare(cc, number);
    }
    else
    {
        int64_t imm = (int64_t)number->bits;
        if (number->type == TAPE_NUMBER_FLOAT)
        {
            float narrow;
            const uint32_t bits = (uint32_t)number->bits;
            memcpy(&narrow, &bits, 4);
            imm = tape_double_imm((double)narrow);
        }
        else if (number->type == TAPE_NUMBER_INT)
        {
            imm = (int32_t)imm;
        }
        value = (TapeValue){ .type = types[number->type], .kind = TAPE_VALUE_IMM, .imm = imm };
    }
    return value;
}

// A number's shape as an operand: what its spelling says (a character's 0, a bit pattern), else none.
static inline uint32_t tape_cc_number_shape(const TapeNumber* number)
{
    return number->text == BUSTER_TAPE_NUMBER_NULL_CHAR ? BUSTER_TAPE_LAST_NULL_CHAR : number->text == BUSTER_TAPE_NUMBER_BIT_PATTERN ? BUSTER_TAPE_LAST_BIT_PATTERN : 0u;
}

static __attribute__((noinline, cold)) TapeExprState tape_cc_vla_name_open(TapeCC* cc, uint32_t type, uint32_t mode);
static __attribute__((noinline, cold)) TapeExprState tape_cc_vla_name_close(TapeCC* cc, bool closing);

// `sizeof(T[runtime_expr])`: opens a TAPE_OP_PAREN(TAPE_KW_SIZEOF) frame to evaluate `runtime_expr` without
// recursion, holding the window tokens from `[` past `)` (#4641).
static __attribute__((noinline, cold)) TapeExprState tape_cc_sizeof_vla_open(TapeCC* cc, uint32_t type)
{
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after sizeof's type");
    const uint32_t resume = cc->pos - cc->hold;
    const uint32_t start = cc->const_pending_start;
    const uint32_t outer = cc->const_pending_outer;
    const uint32_t held = cc->const_pending_held;
    cc->const_pending = 0;
    TapeExprState state = TAPE_EXPR_END;
    bool valid = cc->bail == NULL && tape_cc_is_variable(cc, type);
    uint64_t element_size = 0;
    if (valid)
    {
        const uint32_t element = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
        const uint32_t ecls = tape_cc_class(cc, element);
        element_size = tape_cc_size(cc, element);
        valid = tape_cc_type_complete(cc, element) && ecls != TAPE_CLASS_FUNCTION && ecls != TAPE_CLASS_VOID && ecls != TAPE_CLASS_BITFIELD && ecls != TAPE_CLASS_UNSUPPORTED &&
                element_size > 0 && element_size <= 0x7fffffffu;
    }
    if (valid)
    {
        BUSTER_TAPE_STREAM_REFUSE(cc, "sizeof of a variable length array type name");
        cc->pos = cc->hold + start;
        cc->sizeof_vla_held = held;
        cc->sizeof_vla_active = 1;
        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_SIZEOF, .a = (uint32_t)element_size, .b = resume, .c = outer });
        cc->last = 0;
        state = TAPE_EXPR_OPERAND;
    }
    else
    {
        const uint32_t moved = held - cc->hold;
        cc->hold = outer == UINT32_MAX ? UINT32_MAX : outer - moved;
        tape_cc_bail(cc, "sizeof of a type that has no size");
    }
    return state;
}

static __attribute__((noinline, cold)) TapeExprState tape_cc_sizeof_vla_close(TapeCC* cc, bool closing)
{
    const TapeOp op = *cc->otop;
    cc->otop -= 1;
    TapeExprState state = TAPE_EXPR_END;
    const uint32_t moved = cc->sizeof_vla_held - cc->hold;
    const uint32_t resume_pos = cc->hold + op.b;
    const uint32_t restored_hold = op.c == UINT32_MAX ? UINT32_MAX : op.c - moved;
    cc->sizeof_vla_active = 0;
    if (!closing || cc->pos == 0 || cc->kinds[cc->pos - 1u] != TAPE_RBRACKET || cc->pos + 1u != resume_pos)
    {
        cc->hold = restored_hold;
        tape_cc_bail(cc, "expected ] and ) after sizeof's variable array length");
    }
    else
    {
        TapeValue* const v = cc->vtop;
        if (v->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, v);
        }
        const uint32_t cls = tape_cc_decay(cc, v);
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
        {
            cc->hold = restored_hold;
            tape_cc_bail(cc, "a variable length array's size that isn't an integer");
        }
        else
        {
            if (cls != TAPE_CLASS_U64)
            {
                tape_cc_convert(cc, v, cls, BUSTER_TAPE_T_ULONG);
            }
            else
            {
                v->type = BUSTER_TAPE_T_ULONG;
            }
            const uint64_t elem_size = (uint64_t)op.a;
            if (elem_size != 1u)
            {
                if (v->kind == TAPE_VALUE_IMM)
                {
                    v->imm = (int64_t)((uint64_t)v->imm * elem_size);
                }
                else
                {
                    tape_cc_to_reg(cc, v, TAPE_CLASS_U64);
                    if ((elem_size & (elem_size - 1u)) == 0)
                    {
                        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, v->reg);
                        tape_x_imm8(cc, (uint8_t)__builtin_ctzll(elem_size));
                    }
                    else
                    {
                        const bool small = elem_size <= 127u;
                        tape_x_rr(cc, (small ? 0x6bu : 0x69u) | BUSTER_TAPE_X_W, v->reg, v->reg);
                        const int32_t imm = (int32_t)elem_size;
                        memcpy(cc->cp, &imm, 4);
                        cc->cp += small ? 1 : 4;
                    }
                }
            }
            cc->last_sizeof_type = BUSTER_TAPE_T_ULONG;
            cc->last = BUSTER_TAPE_LAST_SIZEOF;
            cc->pos = resume_pos;
            cc->hold = restored_hold;
            state = TAPE_EXPR_OPERATOR;
        }
    }
    return state;
}

// typeof's operands and __auto_type's initializers read ahead of their specifiers: frames too (c_tape_typeof.c).
static uint32_t tape_cc_typeof_lead(TapeCC* cc);
static __attribute__((noinline, cold)) bool tape_cc_typeof_open(TapeCC* cc, uint32_t restart, uint32_t at, uint32_t flags);
static __attribute__((noinline, cold)) bool tape_cc_typeof_qualified(TapeCC* cc, uint32_t restart, uint32_t first);
static __attribute__((noinline, cold)) uint32_t tape_cc_typeof_generic_type(TapeCC* cc, uint32_t from, uint32_t start);

// Whether the type name at `first` tokens after the current one may be a typeof after qualifiers, `const typeof(`:
// a qualifier followed by typeof or by another qualifier (tape_cc_typeof_qualified reads the rest). One test where a
// type name starts with a qualifier, `(const char *)`, without a branch before it; at a window's end the token after
// is the padding's, which says no (#4622).
static inline uint32_t tape_cc_typeof_lead_qualified(const TapeCC* cc, uint32_t first)
{
    const uint32_t k0 = cc->kinds[cc->pos + first];
    const uint32_t k1 = cc->kinds[cc->pos + first + 1u];
    const uint32_t qualifier0 = (uint32_t)(k0 == TAPE_KW_CONST) | (uint32_t)(k0 == TAPE_KW_VOLATILE) | (uint32_t)(k0 == TAPE_KW_RESTRICT);
    const uint32_t qualifier1 = (uint32_t)(k1 == TAPE_KW_CONST) | (uint32_t)(k1 == TAPE_KW_VOLATILE) | (uint32_t)(k1 == TAPE_KW_RESTRICT);
    return qualifier0 & (qualifier1 | (uint32_t)(k1 == TAPE_KW_TYPEOF));
}
static __attribute__((noinline, cold)) TapeExprState tape_cc_typeof_close(TapeCC* cc, uint32_t token);

static TapeExprState tape_cc_compound_filled(TapeCC* cc);

// The operand at the current token, which is none of the loop's own: its value pushed, or its operator. The state after it.
static __attribute__((noinline)) TapeExprState tape_cc_operand_slow(TapeCC* cc, uint32_t kind)
{
    TapeExprState state = TAPE_EXPR_OPERATOR;
    TapeValue* const v = cc->vtop + 1;
    if (v >= cc->values + BUSTER_TAPE_VALUE_STACK - 8u)
    {
        // `v` is inside the stack (tape_cc_push_op bounds it), and the operator waiting for it still finds an operand
        // when the expression ends here: a reduction one short would read under the stack (#4485).
        tape_cc_bail(cc, "an expression with too many operands for the path");
        *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
        cc->vtop = v;
        return TAPE_EXPR_END;
    }
    switch (kind)
    {
        case TAPE_NUMBER:
        {
            const TapeNumber* number = cc->tape->numbers + cc->data[cc->pos];
            *v = tape_cc_number_operand(cc, number);
            // (A character constant a number holds: its mark, for -Wstring-plus-char, unless an __extension__
            // stands before it, whose operand clang doesn't take for the literal: #4729.)
            if (__builtin_expect(number->text == BUSTER_TAPE_NUMBER_NULL_CHAR || number->text == BUSTER_TAPE_NUMBER_CHAR, 0) &&
                (cc->extension_at == 0 || cc->pos != cc->extension_at))
            {
                v->flags |= BUSTER_TAPE_VALUE_CHAR;
            }
            cc->extension_at = 0;
            cc->last = tape_cc_number_shape(number);
            cc->vtop = v;
            cc->pos += 1;
            break;
        }
        case TAPE_CHAR:
            // A character constant as an int's, marked on its value for -Wstring-plus-char (#4729); a
            // -fshort-wchar L'x' carries the top bit and is an unsigned short's, a wchar_t's (#4251).
            *v = (TapeValue){ .type = (cc->data[cc->pos] & 0x80000000u) != 0 ? BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT) : BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM,
                               .imm = (int64_t)(cc->data[cc->pos] & 0x7fffffffu) };
            if (__builtin_expect(cc->extension_at == 0 || cc->pos != cc->extension_at, 1))
            {
                v->flags = BUSTER_TAPE_VALUE_CHAR;
            }
            cc->extension_at = 0;
            cc->vtop = v;
            cc->pos += 1;
            break;
        case TAPE_INT_PATTERN:
            // An int as TAPE_INT's, whose spelling is a bit pattern's (BUSTER_TAPE_NUMBER_BIT_PATTERN).
            *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = (int64_t)cc->data[cc->pos] };
            cc->last = BUSTER_TAPE_LAST_BIT_PATTERN;
            cc->vtop = v;
            cc->pos += 1;
            break;
        case TAPE_STRING:
            tape_cc_string_operand(cc, v, true);
            cc->vtop = v;
            break;
        case TAPE_KW_EXTENSION:
            cc->pos += 1;
            cc->extension_at = cc->pos;
            state = TAPE_EXPR_OPERAND;
            break;
        case TAPE_KW_FUNC_NAME:
            // The function's name, a string literal of its own; __PRETTY_FUNCTION__'s is the function's signature as
            // clang spells it (`long f(int)`, #4345).
            if (cc->scope_depth == 0)
            {
                tape_cc_bail(cc, "__func__ outside a function");
                *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
            }
            else if (cc->data[cc->pos] == cc->id_pretty_function)
            {
                tape_cc_pretty_function_operand(cc, v);
            }
            else
            {
                tape_cc_name_operand(cc, tape_ident_text(cc->tape->names, cc->pending_name), tape_ident_length(cc->tape->names, cc->pending_name), v);
            }
            cc->vtop = v;
            cc->pos += 1;
            break;
        case TAPE_KW_SIZEOF:
        case TAPE_KW_ALIGNOF:
        {
            // (_Alignof's spelling, not __alignof__'s: of an expression it is -Wgnu-alignof-expression's, #3820.)
            const bool c11_alignof = kind == TAPE_KW_ALIGNOF && cc->data[cc->pos] == cc->id_c11_alignof;
            cc->pos += 1;
            if (tape_cc_peek(cc, 0) == TAPE_LPAREN && tape_cc_peek(cc, 1) != TAPE_KW_EXTENSION && tape_cc_starts_type_at(cc, 1))
            {
                if (__builtin_expect(((uint32_t)(tape_cc_peek(cc, 1) == TAPE_KW_TYPEOF) | tape_cc_typeof_lead_qualified(cc, 1)) != 0, 0) && tape_cc_typeof_qualified(cc, cc->pos - 1u, cc->pos + 1u))
                {
                    // Its operand first, then sizeof again (c_tape_typeof.c).
                    state = TAPE_EXPR_OPERAND;
                }
                else
                {
                    cc->pos += 1;
                    const bool allow_vla = cc->unevaluated == 0 && cc->dead == 0 && cc->constant == 0 && cc->scope_depth != 0 && cc->const_pending == 0 && cc->sizeof_vla_active == 0;
                    cc->array_declaration = (uint8_t)(allow_vla ? 2u : 0u);
                    const uint32_t type = tape_cc_type_name(cc);
                    cc->array_declaration = 0;
                    if (__builtin_expect(cc->const_pending != 0, 0))
                    {
                        state = kind == TAPE_KW_SIZEOF && tape_cc_is_variable(cc, type) ? tape_cc_sizeof_vla_open(cc, type)
                                                                                        : tape_cc_vla_name_open(cc, type, kind == TAPE_KW_ALIGNOF ? 2u : 1u);
                    }
                    else
                    {
                    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after sizeof's type");
                    const uint32_t cls = tape_cc_class(cc, type);
                    uint64_t value = 1;
                    bool variable = false;
                    if (cls == TAPE_CLASS_UNSUPPORTED || (cls != TAPE_CLASS_VOID && cls != TAPE_CLASS_FUNCTION && !tape_cc_type_complete(cc, type)))
                    {
                        // (A variable length array's is its slot's, c_tape_vla.c.)
                        variable = cls == TAPE_CLASS_ARRAY && kind == TAPE_KW_SIZEOF && tape_cc_is_variable(cc, type);
                        if (!variable)
                        {
                            tape_cc_bail(cc, "sizeof of a type that has no size");
                        }
                    }
                    else if (cls != TAPE_CLASS_VOID && cls != TAPE_CLASS_FUNCTION)
                    {
                        value = kind == TAPE_KW_SIZEOF ? tape_cc_size(cc, type) : tape_cc_align(cc, type);
                    }
                    else if (cls == TAPE_CLASS_FUNCTION && kind == TAPE_KW_ALIGNOF)
                    {
                        // A function's alignment is 4 in clang, its size 1 as void's (GNU's).
                        value = 4;
                    }
                    if (kind == TAPE_KW_SIZEOF)
                    {
                        tape_cc_sizeof_memory_shape(cc, v, type);
                    }
                    cc->last_sizeof_type = type;
                    cc->last = kind == TAPE_KW_SIZEOF ? BUSTER_TAPE_LAST_SIZEOF : 0;
                    *v = (TapeValue){ .type = BUSTER_TAPE_T_ULONG, .kind = TAPE_VALUE_IMM, .imm = (int64_t)value };
                    if (__builtin_expect(variable, 0))
                    {
                        tape_cc_vla_sizeof(cc, v, type);
                    }
                    cc->vtop = v;
                    }
                }
            }
            else
            {
                // (__alignof__'s operand, whether a name alone: tape_cc_alignof_declared.)
                const uint32_t plain = kind == TAPE_KW_ALIGNOF ? tape_cc_alignof_plain(cc) : 0u;
                uint32_t unset_reads = cc->unevaluated_unset_reads;
#if BUSTER_TAPE_WALL
                // (Reached code, for the close's -Wuninitialized leave: this sizeof's own dead/unevaluated
                // increments follow the push.)
                if (kind == TAPE_KW_SIZEOF && tape_wall_reaches_open(cc))
                {
                    unset_reads |= 0x40000000u;
                }
#endif
                tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_SIZEOF, .prec = BUSTER_TAPE_PREC_UNARY, .token = (uint8_t)kind, .a = kind == TAPE_KW_SIZEOF ? unset_reads : plain, .b = cc->calls, .c = cc->unseen });
                tape_cc_dead_enter(cc);
                cc->unevaluated += 1;
                if (c11_alignof)
                {
                    tape_cc_bail(cc, "_Alignof of an expression (-Wgnu-alignof-expression)");
                }
                state = TAPE_EXPR_OPERAND;
            }
            break;
        }
        case TAPE_KW_CONSTANT_P:
            // `__builtin_constant_p(`: a call's frame whose argument is read as a constant expression's (the
            // diagnostics of its operations as where they are evaluated, a GOT object's name its symbol) into code that
            // isn't kept, as clang doesn't evaluate it either; the answer reads what that code was (tape_cc_constant_p,
            // #4122). The callee's value keeps where the code starts, in the code that isn't kept, what the code around
            // it did unseen (TapeCC.unseen), which the argument's starts at 0, and whether the constant expression around
            // it was another's argument (TapeCC.constant_p).
            cc->pos += 1;
            if (tape_cc_peek(cc, 0) != TAPE_LPAREN)
            {
                tape_cc_bail(cc, "__builtin_constant_p that isn't called");
                *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
                cc->vtop = v;
            }
            else
            {
                // In the program's floating-point environment (#4248) clang answers by its evaluator's rules there: an
                // argument without an effect is compiled into kept code (tape_cc_constant_p_live). The callee's index
                // says so (4), where that environment is the one (8), the enclosing argument's TapeCC.fp_folded (16),
                // and, outside that environment, an argument that reads a name clang can't (32,
                // tape_cc_constant_p_runtime).
                const bool fenv = tape_cc_fp_runtime(cc);
                const bool live = __builtin_expect(fenv, 0) && tape_cc_constant_p_live(cc);
                const uint32_t runtime = !fenv && tape_cc_constant_p_runtime(cc);
                const uint32_t folded = cc->fp_folded;
                if (live)
                {
                    cc->fp_query += 1;
                    cc->fp_folded = 0;
                }
                else
                {
                    tape_cc_dead_enter(cc);
                    cc->constant += 1;
                }
                *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_BUILTIN, .index = (uint8_t)(cc->unseen | cc->constant_p << 1 | (uint32_t)live << 2 | (uint32_t)fenv << 3 | folded << 4 | runtime << 5),
                                  .disp = TAPE_BUILTIN_CONSTANT_P, .sym = (uint32_t)(cc->cp - cc->compiled->scratch) };
                cc->unseen = 0;
                cc->constant_p = 1;
                cc->vtop = v;
                tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(v - cc->values) });
                cc->pos += 1;
                state = TAPE_EXPR_OPERAND;
            }
            break;
        case TAPE_KW_OFFSETOF:
        {
            cc->pos += 1;
            tape_cc_expect(cc, TAPE_LPAREN, "expected ( after offsetof");
            const uint32_t type = tape_cc_type_name(cc);
            uint32_t variable = 0;
            uint64_t scale = 0;
            const int64_t offset = tape_cc_offsetof(cc, type, &variable, &scale);
            *v = (TapeValue){ .type = BUSTER_TAPE_T_ULONG, .kind = TAPE_VALUE_IMM, .imm = offset };
            cc->vtop = v;
            if (__builtin_expect(variable != 0, 0))
            {
                tape_cc_offsetof_variable(cc, v, variable, scale, offset);
            }
            break;
        }
        case TAPE_KW_GENERIC:
            // Its controlling expression is an operand of a frame whose commas and parenthesis tape_cc_special reads.
            cc->pos += 1;
            tape_cc_expect(cc, TAPE_LPAREN, "expected ( after _Generic");
            tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_GENERIC, .flags = BUSTER_TAPE_OP_GENERIC_CONTROL });
            tape_cc_dead_enter(cc);
            cc->unevaluated += 1;
            state = TAPE_EXPR_OPERAND;
            break;
        case TAPE_KW_BIT_CAST:
            // clang's keyword (#4716): its call opens as a builtin's name's does (operand_ident_lparen).
            *v = (TapeValue){ .type = BUSTER_TAPE_T_UNSUPPORTED, .kind = TAPE_VALUE_BUILTIN, .imm = TAPE_BUILTIN_BIT_CAST };
            cc->vtop = v;
            if (tape_cc_peek(cc, 1) != TAPE_LPAREN)
            {
                tape_cc_bail(cc, "expected ( after __builtin_bit_cast");
                state = TAPE_EXPR_END;
            }
            else
            {
                tape_cc_bit_cast_open(cc, v, cc->pos);
                state = TAPE_EXPR_OPERAND;
            }
            break;
        case TAPE_KW_VA_ARG:
        case TAPE_KW_CONVERTVECTOR:
            // `(`, the list (the vector), `,`, the type, `)`: the operand is one of a frame the comma closes.
            cc->pos += 1;
            tape_cc_expect(cc, TAPE_LPAREN, kind == TAPE_KW_VA_ARG ? "expected ( after va_arg" : "expected ( after __builtin_convertvector");
            tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = (uint8_t)kind });
            state = TAPE_EXPR_OPERAND;
            break;
        case TAPE_AMPAMP:
            // A label's address (GNU): `&&name`, in a function's code. (A static object's initializer has its own way.)
            if (tape_cc_peek(cc, 1) != TAPE_IDENT || cc->scope_depth == 0 || cc->constant != 0)
            {
                tape_cc_bail(cc, cc->constant != 0 ? "a label's address in a constant expression the path doesn't fold" : "an expression the path doesn't read (&& where an operand should be)");
                state = TAPE_EXPR_END;
            }
            else
            {
                TapeLabel* const label = tape_cc_label(cc, cc->data[cc->pos + 1u]);
                BUSTER_TAPE_WALL_LABEL_USED(cc, label);
                cc->pos += 2;
                cc->label_addresses = true;
                const uint32_t reg = tape_cc_gp_alloc(cc);
                tape_cc_label_address(cc, reg, label);
                *v = (TapeValue){ .type = BUSTER_TAPE_T_VOID + 1u, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
                cc->vtop = v;
            }
            break;
        case TAPE_KW_RESERVED:
        {
            // __real__ and __imag__ (#4252: c_check_complex.c's folds), clang's unary operators: their operand's part
            // (tape_cc_complex_part), as the operator is applied. Another keyword the path doesn't take leaves.
            const char* const spelled = tape_ident_text(cc->tape->names, cc->data[cc->pos]);
            const bool real = strcmp(spelled, "__real__") == 0;
            const bool imag = strcmp(spelled, "__imag__") == 0;
            if (real || imag)
            {
                tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PART, .prec = BUSTER_TAPE_PREC_UNARY, .token = TAPE_KW_RESERVED, .a = (uint32_t)imag });
                cc->pos += 1;
                state = TAPE_EXPR_OPERAND;
            }
            else
            {
                tape_cc_bail(cc, "an expression the path doesn't read (_Generic, a statement expression, a builtin's keyword) or a syntax error");
                state = TAPE_EXPR_END;
            }
            break;
        }
        case TAPE_RBRACE:
            state = tape_cc_compound_filled(cc);
            break;
        default:
            tape_cc_bail(cc, kind == TAPE_EOF ? "the unit ends inside an expression" : "an expression the path doesn't read (_Generic, a statement expression, a builtin's keyword) or a syntax error");
            state = TAPE_EXPR_END;
            break;
    }
    return state;
}

// Compound literals and statement expressions (c_tape_cc.c): frames of this engine, reached from its rarer branches.
static void tape_cc_compound_open(TapeCC* cc, uint32_t type, int32_t base, bool declaration);
static TapeExprState tape_cc_compound_next(TapeCC* cc);
static void tape_cc_stmt_expr_open(TapeCC* cc);
static TapeExprState tape_cc_stmt_expr_next(TapeCC* cc, bool semicolon);
static TapeExprState tape_cc_stmt_expr_close(TapeCC* cc, uint32_t frame);

// `(` in the operand state, taken: a cast (its type and `)` are read here), a parenthesis, a compound literal or a
// statement expression (whose frames expect an expression next: c_tape_cc.c). `macro`: a macro's body wrote it.
static __attribute__((noinline)) void tape_cc_open_paren(TapeCC* cc, bool macro)
{
    const uint32_t next = tape_cc_peek(cc, 0);
    // (`__extension__` after a parenthesis starts an expression: a type name has none.)
    if (next != TAPE_KW_EXTENSION && tape_cc_starts_type(cc, next, cc->data[cc->pos]))
    {
        if (__builtin_expect(((uint32_t)(next == TAPE_KW_TYPEOF) | tape_cc_typeof_lead_qualified(cc, 0)) != 0, 0) && tape_cc_typeof_qualified(cc, cc->pos - 1u, cc->pos))
        {
            // (Its operand first, then the parenthesis again: c_tape_typeof.c.)
        }
        else
        {
            cc->array_declaration = 2;
            const uint32_t type = tape_cc_type_name(cc);
            cc->array_declaration = 0;
            if (__builtin_expect(cc->const_pending != 0, 0))
            {
                (void)tape_cc_vla_name_open(cc, type, 0);
            }
            else
            {
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a cast's type");
            if (tape_cc_peek(cc, 0) == TAPE_LBRACE)
            {
                tape_cc_compound_open(cc, type, 0, false);
            }
            else
            {
#if BUSTER_TAPE_DWARF
                tape_dwarf_cast(cc);
#endif
                tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CAST, .prec = BUSTER_TAPE_PREC_UNARY, .a = type });
            }
            }
        }
    }
    else if (next == TAPE_LBRACE)
    {
        tape_cc_stmt_expr_open(cc);
    }
    else
    {
        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .flags = (uint8_t)((uint32_t)macro * BUSTER_TAPE_OP_MACRO) });
    }
}

// _Generic's associations from the current token: the index of the one the controlling type picks (the default's
// where no type matches), UINT32_MAX for none. The tokens are only looked at.
// A _Generic association's type `type`, its tokens read from `from` (counted from the hold) to here (#3820): one the
// controlling expression, a value after its lvalue conversion, can never have (a qualified type, an array's:
// -Wunreachable-code-generic-assoc), one clang refuses (a function's, an incomplete one), or one compatible with an
// earlier association's `earlier` (an error). An own restrict is inferred from the type name's tokens.
static __attribute__((noinline)) void tape_cc_generic_association(TapeCC* cc, uint32_t type, uint32_t from, const uint32_t* earlier, uint32_t count)
{
    const uint32_t cls = tape_cc_class(cc, type);
    bool qualified = tape_cc_own_qualifiers(type) != 0;
    bool star = false;
    bool any = false;
    for (uint32_t i = cc->hold + from; i < cc->pos; i += 1)
    {
        const uint32_t kind = cc->kinds[i];
        const bool qualifier = kind == TAPE_KW_RESTRICT;
        const bool ends = i + 1u == cc->pos || cc->kinds[i + 1u] == TAPE_RPAREN;
        qualified |= qualifier & ends;
        any |= qualifier;
        star |= kind == TAPE_STAR;
    }
    qualified |= any & !star;
    // (A record's type an attribute made anew, an aligned typedef's, is its tag's to clang: wider for two records of one
    // tag in different scopes.)
    const TapeType* const entry = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    bool compatible = false;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const TapeType* const other = cc->types + (earlier[i] >> BUSTER_TAPE_TYPE_SHIFT);
        const bool records = cls == TAPE_CLASS_RECORD && tape_cc_class(cc, earlier[i]) == TAPE_CLASS_RECORD && entry->tag != 0 && entry->tag == other->tag && entry->kind == other->kind;
        compatible |= records || tape_cc_types_compatible_c(cc, earlier[i], type);
    }
    const bool incomplete = cls == TAPE_CLASS_RECORD && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_COMPLETE) == 0;
    if (qualified | (cls == TAPE_CLASS_ARRAY) | (cls == TAPE_CLASS_FUNCTION) | incomplete | compatible)
    {
        tape_cc_bail(cc, "a _Generic association's type no value has, or one clang refuses (-Wunreachable-code-generic-assoc)");
    }
}

static uint32_t tape_cc_generic_select(TapeCC* cc, uint32_t control_type)
{
    uint32_t outer;
    uint32_t start;
    BUSTER_TAPE_HOLD_BEGIN(cc, start, outer);
    uint32_t chosen = UINT32_MAX;
    uint32_t fallback = UINT32_MAX;
    uint32_t index = 0;
    uint32_t types[BUSTER_TAPE_GENERIC_TYPES];
    uint32_t type_count = 0;
    bool more = true;
    while (more && cc->bail == NULL)
    {
        if (tape_cc_peek(cc, 0) == TAPE_KW_DEFAULT)
        {
            if (fallback != UINT32_MAX)
            {
                tape_cc_bail(cc, "a _Generic with two defaults");
            }
            fallback = index;
            cc->pos += 1;
        }
        else if (type_count == BUSTER_TAPE_GENERIC_TYPES)
        {
            tape_cc_bail(cc, "a _Generic of more associations than the path compares");
        }
        else
        {
            const uint32_t from = cc->pos - cc->hold;
            const uint32_t type = tape_cc_typeof_generic_type(cc, from, cc->pos);
            tape_cc_generic_association(cc, type, from, types, type_count);
            types[type_count] = type;
            type_count += 1;
            if (chosen == UINT32_MAX && tape_cc_types_compatible_c(cc, type, control_type))
            {
                chosen = index;
            }
        }
        tape_cc_expect(cc, TAPE_COLON, "expected : in a _Generic association");
        uint32_t depth = 0;
        bool skipping = true;
        while (skipping)
        {
            const uint32_t kind = tape_cc_peek(cc, 0);
            if (kind == TAPE_EOF)
            {
                tape_cc_bail(cc, "the unit ends inside _Generic");
                skipping = false;
                more = false;
            }
            else if (depth == 0 && kind == TAPE_COMMA)
            {
                cc->pos += 1;
                skipping = false;
            }
            else if (depth == 0 && kind == TAPE_RPAREN)
            {
                skipping = false;
                more = false;
            }
            else
            {
                depth += kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE;
                depth -= kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE;
                cc->pos += 1;
            }
        }
        index += 1;
    }
    BUSTER_TAPE_HOLD_END(cc, start, outer);
    return chosen != UINT32_MAX ? chosen : fallback;
}

static void tape_cc_vector_convert(TapeCC* cc, TapeValue* v, uint32_t type, uint32_t prefix);

// The comma of a va_arg, a __builtin_convertvector or a _Generic, or a _Generic's closing parenthesis, taken: what
// follows it is read here. The state after it.
static __attribute__((noinline)) TapeExprState tape_cc_special(TapeCC* cc, bool closing)
{
    BUSTER_TAPE_STREAM_REFUSE(cc, "a compound literal, a statement expression, _Generic, va_arg or their kin");
    TapeOp* const op = cc->otop;
    TapeExprState state = TAPE_EXPR_OPERATOR;
    if (op->token == TAPE_KW_IF || op->token == TAPE_KW_DO || op->token == TAPE_KW_WHILE || op->token == TAPE_KW_FOR || op->token == TAPE_KW_TYPEOF)
    {
        // A statement expression's if, do or while condition, a for's step, or typeof's operand: its `)` closes it
        // (c_tape_cc.c); a comma inside it is the comma operator's.
        if (closing)
        {
            state = tape_cc_stmt_expr_close(cc, op->token);
        }
        else
        {
            tape_cc_discard(cc, cc->vtop);
            cc->vtop -= 1;
            state = TAPE_EXPR_OPERAND;
        }
    }
    else if (op->token == TAPE_KW_SIZEOF)
    {
        state = op->flags != 0 ? tape_cc_vla_name_close(cc, closing) : tape_cc_sizeof_vla_close(cc, closing);
    }
    else if (op->token == TAPE_KW_AUTO_TYPE)
    {
        // A typeof's operand, or an __auto_type's initializer, read ahead (c_tape_typeof.c).
        state = tape_cc_typeof_close(cc, closing ? TAPE_RPAREN : TAPE_COMMA);
    }
    else if (op->token == TAPE_LBRACE || op->token == TAPE_SEMI)
    {
        // A compound literal's element ends at its comma, or a statement expression's declarator or comma operator.
        if (closing)
        {
            tape_cc_bail(cc, op->token == TAPE_LBRACE ? "a ) inside a compound literal" : "a ) inside a statement expression");
            state = TAPE_EXPR_END;
        }
        else
        {
            state = op->token == TAPE_LBRACE ? tape_cc_compound_next(cc) : tape_cc_stmt_expr_next(cc, false);
        }
    }
    else if (op->token == TAPE_KW_VA_ARG)
    {
        // Its type and `)` follow, and the list on top becomes the argument's object.
        cc->otop -= 1;
        if (closing)
        {
            tape_cc_bail(cc, "va_arg without its type");
        }
        else
        {
            const uint32_t type = tape_cc_type_name(cc);
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after va_arg's type");
            tape_cc_va_arg(cc, cc->vtop, type);
            // Its value is no object (#4719): marked without a branch.
            cc->vtop->flags |= (uint8_t)(((BUSTER_TAPE_KINDS_MEMORY >> cc->vtop->kind) & 1u) * BUSTER_TAPE_VALUE_TEMPORARY);
            // va_arg is <stdarg.h>'s macro, whose body the full pipeline doesn't question as an unused value (#3820).
            cc->last = BUSTER_TAPE_LAST_EFFECT;
        }
    }
    else if (op->token == TAPE_KW_CONVERTVECTOR)
    {
        // Its type and `)` follow, and the vector on top is converted to it (an unused one is a value clang warns of):
        // all of it, or a shuffle's first elements, for which the shuffle left a's copy (the frame's a, b and c: their
        // count, the copy's slot and type; tape_cc_vector_shuffle). A copy something else took is no such operand.
        const uint32_t prefix = op->a;
        const TapeValue* const v = cc->vtop;
        const bool copy = v->kind == TAPE_VALUE_LOCAL && v->reg == TAPE_RBP && (uint32_t)v->disp == op->b && v->type == op->c;
        cc->otop -= 1;
        if (closing)
        {
            tape_cc_bail(cc, "a __builtin_convertvector without its type");
        }
        else if (prefix != 0 && !copy)
        {
            tape_cc_bail(cc, "a __builtin_convertvector of an operation on a shuffle's first elements");
        }
        else
        {
            const uint32_t type = tape_cc_type_name(cc);
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after __builtin_convertvector's type");
            tape_cc_vector_convert(cc, cc->vtop, type, prefix);
        }
    }
    else
    {
        bool next = !closing;
        if ((op->flags & BUSTER_TAPE_OP_GENERIC_CONTROL) != 0)
        {
            // Lvalue conversion keeps a bit-field's declared type here, without integer promotion.
            // The controlling expression's code isn't kept.
            TapeValue* const v = cc->vtop;
            uint32_t type = v->type;
            if (tape_cc_class(cc, type) == TAPE_CLASS_BITFIELD)
            {
                type = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
            }
            else
            {
                (void)tape_cc_decay(cc, v);
                type = v->type;
            }
            type = tape_cc_unqualified(type);
            tape_cc_discard(cc, v);
            cc->vtop -= 1;
            tape_cc_dead_leave(cc);
            cc->unevaluated -= 1;
            op->flags = 0;
            op->a = type;
            op->c = UINT32_MAX;
            op->b = closing ? UINT32_MAX : tape_cc_generic_select(cc, type);
            if (op->b == UINT32_MAX)
            {
                tape_cc_bail(cc, "a _Generic that no association answers");
                next = false;
            }
        }
        else if ((op->flags & BUSTER_TAPE_OP_GENERIC_DEAD) != 0)
        {
            tape_cc_discard(cc, cc->vtop);
            cc->vtop -= 1;
            tape_cc_dead_leave(cc);
            cc->detached -= 1;
            op->flags = 0;
        }
        else if (cc->vtop->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, cc->vtop);
        }
        if (next)
        {
            // The next association: its type or `default`, its colon; its expression's code is kept if it is the chosen one.
            op->c += 1;
            if (tape_cc_peek(cc, 0) == TAPE_KW_DEFAULT)
            {
                cc->pos += 1;
            }
            else
            {
                (void)tape_cc_typeof_generic_type(cc, cc->hold != UINT32_MAX ? cc->pos - cc->hold : 0u, cc->pos);
            }
            tape_cc_expect(cc, TAPE_COLON, "expected : in a _Generic association");
            if (op->c != op->b)
            {
                op->flags = BUSTER_TAPE_OP_GENERIC_DEAD;
                tape_cc_dead_enter(cc);
                cc->detached += 1;
            }
            state = TAPE_EXPR_OPERAND;
        }
        else
        {
            // (The chosen arm's value isn't a literal for -Wstring-plus-char: #4729. At the frame's pop the
            // value on top is it, or below it where the unit already left.)
            if (__builtin_expect(cc->vtop->kind == TAPE_VALUE_IMM && (cc->vtop->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
            {
                cc->vtop->flags &= (uint8_t)~BUSTER_TAPE_VALUE_CHAR;
            }
            cc->otop -= 1;
        }
    }
    return state;
}

// ---------------------------------------------------------------------------------------------------------------------
// The loop.

// What follows an identifier or a small constant, for the pair's jump.
typedef enum TapeFollow
{
    TAPE_FOLLOW_OTHER,
    TAPE_FOLLOW_RPAREN,
    TAPE_FOLLOW_COMMA,
    TAPE_FOLLOW_SEMI,
    TAPE_FOLLOW_ARROW,
    TAPE_FOLLOW_DOT,
    TAPE_FOLLOW_LPAREN,
    TAPE_FOLLOW_LBRACKET,
    TAPE_FOLLOW_RBRACKET,
    TAPE_FOLLOW_ASSIGN,
    TAPE_FOLLOW_BINARY,
    TAPE_FOLLOW_QUESTION,
    TAPE_FOLLOW_COLON,
    TAPE_FOLLOW_END,           // the window's end: the pair isn't whole yet
    TAPE_FOLLOW_COUNT
} TapeFollow;

// Case 0 to 15 are no token's: a kind the table doesn't list is an error's.
#define BUSTER_TAPE_LEAD_IDENT 16u
#define BUSTER_TAPE_LEAD_INT 32u
#define BUSTER_TAPE_LEAD_SINGLE 48u
_Static_assert(TAPE_FOLLOW_COUNT <= 16u, "a lead's follows fit its sixteen cases");

static const uint8_t tape_expr_follows[256] = {
    [TAPE_RPAREN] = TAPE_FOLLOW_RPAREN,
    [TAPE_COMMA] = TAPE_FOLLOW_COMMA,
    [TAPE_SEMI] = TAPE_FOLLOW_SEMI,
    [TAPE_RBRACE] = TAPE_FOLLOW_SEMI,
    [TAPE_ARROW] = TAPE_FOLLOW_ARROW,
    [TAPE_DOT] = TAPE_FOLLOW_DOT,
    [TAPE_LPAREN] = TAPE_FOLLOW_LPAREN,
    [TAPE_LBRACKET] = TAPE_FOLLOW_LBRACKET,
    [TAPE_RBRACKET] = TAPE_FOLLOW_RBRACKET,
    [TAPE_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_STAR_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_SLASH_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_PERCENT_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_PLUS_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_MINUS_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_SHL_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_SHR_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_AMP_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_CARET_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_PIPE_ASSIGN] = TAPE_FOLLOW_ASSIGN,
    [TAPE_STAR] = TAPE_FOLLOW_BINARY,
    [TAPE_SLASH] = TAPE_FOLLOW_BINARY,
    [TAPE_PERCENT] = TAPE_FOLLOW_BINARY,
    [TAPE_PLUS] = TAPE_FOLLOW_BINARY,
    [TAPE_MINUS] = TAPE_FOLLOW_BINARY,
    [TAPE_SHL] = TAPE_FOLLOW_BINARY,
    [TAPE_SHR] = TAPE_FOLLOW_BINARY,
    [TAPE_AMP] = TAPE_FOLLOW_BINARY,
    [TAPE_CARET] = TAPE_FOLLOW_BINARY,
    [TAPE_PIPE] = TAPE_FOLLOW_BINARY,
    [TAPE_LT] = TAPE_FOLLOW_BINARY,
    [TAPE_GT] = TAPE_FOLLOW_BINARY,
    [TAPE_LE] = TAPE_FOLLOW_BINARY,
    [TAPE_GE] = TAPE_FOLLOW_BINARY,
    [TAPE_EQ] = TAPE_FOLLOW_BINARY,
    [TAPE_NE] = TAPE_FOLLOW_BINARY,
    [TAPE_AMPAMP] = TAPE_FOLLOW_BINARY,
    [TAPE_PIPEPIPE] = TAPE_FOLLOW_BINARY,
    [TAPE_QUESTION] = TAPE_FOLLOW_QUESTION,
    [TAPE_COLON] = TAPE_FOLLOW_COLON,
    [TAPE_END] = TAPE_FOLLOW_END,
};

// An operand token's first case: an identifier's and a small constant's sixteen, or the token's own.
static const uint8_t tape_expr_leads[256] = {
    [TAPE_IDENT] = BUSTER_TAPE_LEAD_IDENT,
    [TAPE_INT] = BUSTER_TAPE_LEAD_INT,
    [TAPE_END] = BUSTER_TAPE_LEAD_SINGLE + 0,
    [TAPE_LPAREN] = BUSTER_TAPE_LEAD_SINGLE + 1,
    [TAPE_MINUS] = BUSTER_TAPE_LEAD_SINGLE + 2,
    [TAPE_PLUS] = BUSTER_TAPE_LEAD_SINGLE + 2,
    [TAPE_BANG] = BUSTER_TAPE_LEAD_SINGLE + 2,
    [TAPE_TILDE] = BUSTER_TAPE_LEAD_SINGLE + 2,
    [TAPE_STAR] = BUSTER_TAPE_LEAD_SINGLE + 2,
    [TAPE_AMP] = BUSTER_TAPE_LEAD_SINGLE + 2,
    [TAPE_INC] = BUSTER_TAPE_LEAD_SINGLE + 2,
    [TAPE_DEC] = BUSTER_TAPE_LEAD_SINGLE + 2,
    [TAPE_RPAREN] = BUSTER_TAPE_LEAD_SINGLE + 3,
    [TAPE_EOF] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_NUMBER] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_INT_PATTERN] = BUSTER_TAPE_LEAD_SINGLE + 5,
    [TAPE_CHAR] = BUSTER_TAPE_LEAD_SINGLE + 6,
    [TAPE_STRING] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_LBRACKET] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_RBRACKET] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_LBRACE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_RBRACE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_SEMI] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_COMMA] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_COLON] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_QUESTION] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_DOT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_ARROW] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_ELLIPSIS] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_SLASH] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_PERCENT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_SHL] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_SHR] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_CARET] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_PIPE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_LT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_GT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_LE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_GE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_EQ] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_NE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_AMPAMP] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_PIPEPIPE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_STAR_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_SLASH_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_PERCENT_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_PLUS_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_MINUS_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_SHL_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_SHR_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_AMP_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_CARET_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_PIPE_ASSIGN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_VOID] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_CHAR] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_SHORT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_INT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_LONG] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_FLOAT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_DOUBLE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_SIGNED] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_UNSIGNED] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_BOOL] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_COMPLEX] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_INT128] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_FLOAT128] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_SMALL_FLOAT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_STRUCT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_UNION] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_ENUM] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_TYPEOF] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_AUTO_TYPE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_CONST] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_VOLATILE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_RESTRICT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_ATOMIC] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_TYPEDEF] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_EXTERN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_STATIC] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_AUTO] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_REGISTER] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_INLINE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_NORETURN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_THREAD_LOCAL] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_ALIGNAS] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_ATTRIBUTE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_EXTENSION] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_ASM] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_STATIC_ASSERT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_IF] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_ELSE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_WHILE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_DO] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_FOR] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_SWITCH] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_CASE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_DEFAULT] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_BREAK] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_CONTINUE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_RETURN] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_GOTO] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_LABEL] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_SIZEOF] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_ALIGNOF] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_GENERIC] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_VA_ARG] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_OFFSETOF] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_TYPES_COMPATIBLE] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_CHOOSE_EXPR] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_CONSTANT_P] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_CONVERTVECTOR] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_FUNC_NAME] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_BIT_CAST] = BUSTER_TAPE_LEAD_SINGLE + 4,
    [TAPE_KW_RESERVED] = BUSTER_TAPE_LEAD_SINGLE + 4,
};

// Every token's operand case at once: pairs[i] is tape_expr_leads[kinds[i]], plus tape_expr_follows[kinds[i + 1]] where
// the token is an identifier or a small constant (another token's follow doesn't count). 64 tokens a step: the two
// tables' lookups are a permute each (a window's kinds are all below TAPE_FRONT_FIRST, 128), the identifiers and
// constants a compare. The expression loop then jumps on one byte it loads, where it looked three tables up one after
// another before its jump could resolve. `kinds` has BUSTER_TAPE_WINDOW_PAD bytes of TAPE_END after its `count`
// tokens, and `pairs` room for 64 past them.
_Static_assert(TAPE_FRONT_FIRST == 128, "a window's kinds index the two halves of a table by a permute");
static __attribute__((noinline)) void tape_cc_pairs_of(const uint8_t* kinds, uint8_t* pairs, uint32_t count)
{
    const __m512i leads_low = _mm512_loadu_si512(tape_expr_leads);
    const __m512i leads_high = _mm512_loadu_si512(tape_expr_leads + 64);
    const __m512i follows_low = _mm512_loadu_si512(tape_expr_follows);
    const __m512i follows_high = _mm512_loadu_si512(tape_expr_follows + 64);
    const __m512i kind_ident = _mm512_set1_epi8(TAPE_IDENT);
    const __m512i kind_int = _mm512_set1_epi8(TAPE_INT);
    for (uint32_t i = 0; i < count; i += 64)
    {
        const __m512i k0 = _mm512_loadu_si512(kinds + i);
        const __m512i k1 = _mm512_loadu_si512(kinds + i + 1u);
        const __m512i lead = _mm512_permutex2var_epi8(leads_low, k0, leads_high);
        const __m512i follow = _mm512_permutex2var_epi8(follows_low, k1, follows_high);
        const __mmask64 counted = _mm512_cmpeq_epi8_mask(k0, kind_ident) | _mm512_cmpeq_epi8_mask(k0, kind_int);
        _mm512_storeu_si512(pairs + i, _mm512_mask_add_epi8(lead, counted, lead, follow));
    }
    // The window's end is its own case, whatever follows it.
    pairs[count] = tape_expr_leads[TAPE_END];
}

#define BUSTER_TAPE_KINDS_PUSHABLE (BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_IMM) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_LOCAL) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_GLOBAL))

// A name's binding pushed as an operand. `called`: its `(` follows (a constant at each case of the pairs).
// (`at` and `at_data`: the name's token and its data, the token after it at at[1], which the -Wall variant reads,
// #4250.)
static inline __attribute__((always_inline)) void tape_expr_push_ident(TapeCC* cc, const uint8_t* at, const uint32_t* at_data, bool called)
{
    const uint32_t ident = at_data[0];
    (void)at;
    BUSTER_TAPE_WALL_NAME(cc, at, at_data);
    // The binding's 16 bytes moved whole: a copy by fields would store them in pieces that a later load of the
    // payload spans, which waits for the stores to retire. The stack's depth is bounded at the operators' pushes
    // (tape_cc_push_op): every operand but a call's arguments, counted at their commas, comes after one.
    TapeValue* const v = cc->vtop + 1;
    const TapeValue* const binding = cc->bindings + ident;
    const __m128i raw = _mm_loadu_si128((const __m128i*)binding);
    const uint32_t kind = binding->kind;
    _mm_storeu_si128((__m128i*)v, raw);
    cc->vtop = v;
    // A use of a long double object without the 80387 (#4744) is the full pipeline's error, so the unit leaves.
    if (__builtin_expect(cc->request->no_x87 && kind != TAPE_VALUE_IMM && kind != TAPE_VALUE_TYPEDEF &&
                         tape_cc_class(cc, binding->type) == TAPE_CLASS_F80, 0))
    {
        tape_cc_bail(cc, "a use of a long double object where the target has no 80387");
    }
#if BUSTER_TAPE_DWARF
    // An enumerator named: its enum is one the debug information has, whoever names the type.
    if (kind == TAPE_VALUE_IMM)
    {
        tape_dwarf_enumerator_used(cc, ident);
    }
#endif
    if (__builtin_expect(((BUSTER_TAPE_KINDS_PUSHABLE >> kind) & 1u) == 0, 0))
    {
        tape_cc_operand_ident_slow(cc, v, ident, called);
    }
}

static inline __attribute__((always_inline)) void tape_expr_push_int(TapeCC* cc, uint32_t value)
{
    TapeValue* const v = cc->vtop + 1;
    *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = (int64_t)value };
    cc->vtop = v;
}

// The expression at the current token compiled: its value is left on top of the value stack, and the current token
// is the first that isn't the expression's.
static void tape_cc_expr(TapeCC* cc, uint32_t mode)
{
    cc->extension_at = 0;
    if (__builtin_expect(cc->fma_marked != 0, 0))
    {
        tape_cc_fma_above(cc);
    }
    TapeOp bottom = { .kind = TAPE_OP_BASE, .prec = 0 };
    BUSTER_TAPE_WALL_BASE(bottom, mode);
    tape_cc_push_op(cc, bottom);
    const TapeOp* const base = cc->otop;
    const uint8_t* kinds = cc->kinds;
    const uint8_t* pairs = cc->pairs;
    const uint32_t* data = cc->data;
    uint32_t pos = cc->pos;
    TapeExprState state = TAPE_EXPR_OPERAND;
    // Direct 1-level dispatch tables for hot transitions (one load from pairs[]/kinds[] instead of two); cold
    // transitions route to operand_dispatch/operator_dispatch to keep the BTB indirect-branch footprint compact (#4594).
    _Static_assert(TAPE_KIND_COUNT == 128u, "update operator_table when adding TapeKind values");
    static const void* const operand_table[64] = {
        [0] = &&operand_dispatch, [1] = &&operand_dispatch, [2] = &&operand_dispatch, [3] = &&operand_dispatch,
        [4] = &&operand_dispatch, [5] = &&operand_dispatch, [6] = &&operand_dispatch, [7] = &&operand_dispatch,
        [8] = &&operand_dispatch, [9] = &&operand_dispatch, [10] = &&operand_dispatch, [11] = &&operand_dispatch,
        [12] = &&operand_dispatch, [13] = &&operand_dispatch, [14] = &&operand_dispatch, [15] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_OTHER] = &&operand_ident_other,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_RPAREN] = &&operand_ident_rparen,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_COMMA] = &&operand_ident_comma,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_SEMI] = &&operand_ident_semi,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_ARROW] = &&operand_ident_member,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_DOT] = &&operand_ident_member,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_LPAREN] = &&operand_ident_lparen,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_LBRACKET] = &&operand_ident_lbracket,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_RBRACKET] = &&operand_ident_rbracket,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_ASSIGN] = &&operand_ident_assign,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_BINARY] = &&operand_ident_binary,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_QUESTION] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_COLON] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_END] = &&operand_dispatch,
        [30] = &&operand_dispatch, [31] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_OTHER] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_RPAREN] = &&operand_int_rparen,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_COMMA] = &&operand_int_comma,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_SEMI] = &&operand_int_semi,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_ARROW] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_DOT] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_LPAREN] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_LBRACKET] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_RBRACKET] = &&operand_int_rbracket,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_ASSIGN] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_BINARY] = &&operand_int_binary,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_QUESTION] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_COLON] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_END] = &&operand_dispatch,
        [46] = &&operand_dispatch, [47] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_SINGLE + 0] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_SINGLE + 1] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_SINGLE + 2] = &&operand_unary,
        [BUSTER_TAPE_LEAD_SINGLE + 3] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_SINGLE + 4] = &&operand_dispatch,
        [BUSTER_TAPE_LEAD_SINGLE + 5] = &&operand_dispatch,
        [54] = &&operand_dispatch, [55] = &&operand_dispatch, [56] = &&operand_dispatch, [57] = &&operand_dispatch,
        [58] = &&operand_dispatch, [59] = &&operand_dispatch, [60] = &&operand_dispatch, [61] = &&operand_dispatch,
        [62] = &&operand_dispatch, [63] = &&operand_dispatch,
    };
    static const void* const operator_table[128] = {
        [TAPE_END] = &&operator_dispatch,
        [TAPE_EOF] = &&operator_dispatch,
        [TAPE_IDENT] = &&operator_dispatch,
        [TAPE_INT] = &&operator_dispatch,
        [TAPE_NUMBER] = &&operator_dispatch,
        [TAPE_STRING] = &&operator_dispatch,
        [TAPE_LPAREN] = &&operator_lparen,
        [TAPE_RPAREN] = &&operator_rparen,
        [TAPE_LBRACKET] = &&operator_lbracket,
        [TAPE_RBRACKET] = &&operator_rbracket,
        [TAPE_LBRACE] = &&operator_dispatch,
        [TAPE_RBRACE] = &&operator_dispatch,
        [TAPE_SEMI] = &&expression_end,
        [TAPE_COMMA] = &&operator_comma,
        [TAPE_COLON] = &&operator_dispatch,
        [TAPE_QUESTION] = &&operator_dispatch,
        [TAPE_DOT] = &&operator_member,
        [TAPE_ARROW] = &&operator_member,
        [TAPE_ELLIPSIS] = &&operator_dispatch,
        [TAPE_TILDE] = &&operator_dispatch,
        [TAPE_BANG] = &&operator_dispatch,
        [TAPE_INC] = &&operator_dispatch,
        [TAPE_DEC] = &&operator_dispatch,
        [TAPE_STAR] = &&operator_binary,
        [TAPE_SLASH] = &&operator_binary,
        [TAPE_PERCENT] = &&operator_binary,
        [TAPE_PLUS] = &&operator_binary,
        [TAPE_MINUS] = &&operator_binary,
        [TAPE_SHL] = &&operator_binary,
        [TAPE_SHR] = &&operator_binary,
        [TAPE_AMP] = &&operator_binary,
        [TAPE_CARET] = &&operator_binary,
        [TAPE_PIPE] = &&operator_binary,
        [TAPE_LT] = &&operator_binary,
        [TAPE_GT] = &&operator_binary,
        [TAPE_LE] = &&operator_binary,
        [TAPE_GE] = &&operator_binary,
        [TAPE_EQ] = &&operator_binary,
        [TAPE_NE] = &&operator_binary,
        [TAPE_AMPAMP] = &&operator_binary,
        [TAPE_PIPEPIPE] = &&operator_binary,
        [TAPE_ASSIGN] = &&operator_assign,
        [TAPE_STAR_ASSIGN] = &&operator_assign,
        [TAPE_SLASH_ASSIGN] = &&operator_assign,
        [TAPE_PERCENT_ASSIGN] = &&operator_assign,
        [TAPE_PLUS_ASSIGN] = &&operator_assign,
        [TAPE_MINUS_ASSIGN] = &&operator_assign,
        [TAPE_SHL_ASSIGN] = &&operator_assign,
        [TAPE_SHR_ASSIGN] = &&operator_assign,
        [TAPE_AMP_ASSIGN] = &&operator_assign,
        [TAPE_CARET_ASSIGN] = &&operator_assign,
        [TAPE_PIPE_ASSIGN] = &&operator_assign,
        [TAPE_KW_VOID] = &&operator_dispatch,
        [TAPE_KW_CHAR] = &&operator_dispatch,
        [TAPE_KW_SHORT] = &&operator_dispatch,
        [TAPE_KW_INT] = &&operator_dispatch,
        [TAPE_KW_LONG] = &&operator_dispatch,
        [TAPE_KW_FLOAT] = &&operator_dispatch,
        [TAPE_KW_DOUBLE] = &&operator_dispatch,
        [TAPE_KW_SIGNED] = &&operator_dispatch,
        [TAPE_KW_UNSIGNED] = &&operator_dispatch,
        [TAPE_KW_BOOL] = &&operator_dispatch,
        [TAPE_KW_COMPLEX] = &&operator_dispatch,
        [TAPE_KW_INT128] = &&operator_dispatch,
        [TAPE_KW_FLOAT128] = &&operator_dispatch,
        [TAPE_KW_SMALL_FLOAT] = &&operator_dispatch,
        [TAPE_KW_STRUCT] = &&operator_dispatch,
        [TAPE_KW_UNION] = &&operator_dispatch,
        [TAPE_KW_ENUM] = &&operator_dispatch,
        [TAPE_KW_TYPEOF] = &&operator_dispatch,
        [TAPE_KW_AUTO_TYPE] = &&operator_dispatch,
        [TAPE_KW_CONST] = &&operator_dispatch,
        [TAPE_KW_VOLATILE] = &&operator_dispatch,
        [TAPE_KW_RESTRICT] = &&operator_dispatch,
        [TAPE_KW_ATOMIC] = &&operator_dispatch,
        [TAPE_KW_TYPEDEF] = &&operator_dispatch,
        [TAPE_KW_EXTERN] = &&operator_dispatch,
        [TAPE_KW_STATIC] = &&operator_dispatch,
        [TAPE_KW_AUTO] = &&operator_dispatch,
        [TAPE_KW_REGISTER] = &&operator_dispatch,
        [TAPE_KW_INLINE] = &&operator_dispatch,
        [TAPE_KW_NORETURN] = &&operator_dispatch,
        [TAPE_KW_THREAD_LOCAL] = &&operator_dispatch,
        [TAPE_KW_ALIGNAS] = &&operator_dispatch,
        [TAPE_KW_ATTRIBUTE] = &&operator_dispatch,
        [TAPE_KW_EXTENSION] = &&operator_dispatch,
        [TAPE_KW_ASM] = &&operator_dispatch,
        [TAPE_KW_STATIC_ASSERT] = &&operator_dispatch,
        [TAPE_KW_IF] = &&operator_dispatch,
        [TAPE_KW_ELSE] = &&operator_dispatch,
        [TAPE_KW_WHILE] = &&operator_dispatch,
        [TAPE_KW_DO] = &&operator_dispatch,
        [TAPE_KW_FOR] = &&operator_dispatch,
        [TAPE_KW_SWITCH] = &&operator_dispatch,
        [TAPE_KW_CASE] = &&operator_dispatch,
        [TAPE_KW_DEFAULT] = &&operator_dispatch,
        [TAPE_KW_BREAK] = &&operator_dispatch,
        [TAPE_KW_CONTINUE] = &&operator_dispatch,
        [TAPE_KW_RETURN] = &&operator_dispatch,
        [TAPE_KW_GOTO] = &&operator_dispatch,
        [TAPE_KW_LABEL] = &&operator_dispatch,
        [TAPE_KW_SIZEOF] = &&operator_dispatch,
        [TAPE_KW_ALIGNOF] = &&operator_dispatch,
        [TAPE_KW_GENERIC] = &&operator_dispatch,
        [TAPE_KW_VA_ARG] = &&operator_dispatch,
        [TAPE_KW_OFFSETOF] = &&operator_dispatch,
        [TAPE_KW_TYPES_COMPATIBLE] = &&operator_dispatch,
        [TAPE_KW_CHOOSE_EXPR] = &&operator_dispatch,
        [TAPE_KW_CONSTANT_P] = &&operator_dispatch,
        [TAPE_KW_CONVERTVECTOR] = &&operator_dispatch,
        [TAPE_KW_FUNC_NAME] = &&operator_dispatch,
        [TAPE_KW_BIT_CAST] = &&operator_dispatch,
        [TAPE_KW_RESERVED] = &&operator_dispatch,
        [TAPE_PRAGMA_PACK] = &&operator_dispatch,
        [TAPE_PRAGMA_LOOP] = &&operator_dispatch,
        [TAPE_PRAGMA_WEAK] = &&operator_dispatch,
        [TAPE_PRAGMA_WEAK_ALIAS] = &&operator_dispatch,
        [TAPE_PRAGMA_FP] = &&operator_dispatch,
        [TAPE_PRAGMA_NONNULL] = &&operator_dispatch,
        [TAPE_PRAGMA_VISIBILITY] = &&operator_dispatch,
        [TAPE_RAW_BYTES] = &&operator_dispatch,
        [TAPE_RAW_FUNC] = &&operator_dispatch,
        [TAPE_INT_PATTERN] = &&operator_dispatch,
        [TAPE_CHAR] = &&operator_dispatch,
        [TAPE_CACHE_DECL_BEGIN] = &&operator_dispatch,
        [TAPE_CACHE_DECL_END] = &&operator_dispatch,
        [TAPE_CACHE_DECL_REPLAY] = &&operator_dispatch,
        [TAPE_PRAGMA_SECTION] = &&operator_dispatch,
    };
    while (state != TAPE_EXPR_END)
    {
    resume:
        if (__builtin_expect(state >= TAPE_EXPR_SPECIAL_COMMA, 0))
        {
            cc->pos = pos;
            state = tape_cc_special(cc, state == TAPE_EXPR_SPECIAL_CLOSE);
            // What a frame's close or comma made has its effects, no operator's shape (#3820).
            cc->last &= BUSTER_TAPE_LAST_EFFECT | BUSTER_TAPE_LAST_NORETURN | BUSTER_TAPE_LAST_MUST_USE;
            kinds = cc->kinds;
            pairs = cc->pairs;
            data = cc->data;
            pos = cc->pos;
        }
        // The operand state: one jump for an identifier or a small constant with what follows it. A case that
        // leaves the state as it is goes straight back to the jump (`continue`).
        while (state == TAPE_EXPR_OPERAND)
        {
        operand_dispatch:
            switch (pairs[pos])
            {
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_RPAREN:
                operand_ident_rparen:
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1u;
                    goto operator_rparen;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_COMMA:
                operand_ident_comma:
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1u;
                    goto operator_comma;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_SEMI:
                operand_ident_semi:
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1;
                    goto expression_end;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_ARROW:
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_DOT:
                operand_ident_member:
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1u;
                    state = TAPE_EXPR_OPERATOR;
                    goto operator_member_after_ident;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_LPAREN:
                operand_ident_lparen:
                {
                    const void* next = operand_table[pairs[pos + 2u]];
                    tape_expr_push_ident(cc, kinds + pos, data + pos, true);
                    // (A library builtin's value, #4253's, lies past the rows' and doesn't come here.)
                    if (__builtin_expect(cc->vtop->kind == TAPE_VALUE_BUILTIN && ((uint64_t)(cc->vtop->imm - TAPE_BUILTIN_PREFETCH) < 2u || (uint64_t)(cc->vtop->imm - TAPE_BUILTIN_ROW) < TAPE_BUILTIN_LIBRARY - TAPE_BUILTIN_ROW ||
                                                                         cc->vtop->imm == TAPE_BUILTIN_LATE + CBUILTIN_FRAME_ADDRESS ||
                                                                         cc->vtop->imm == TAPE_BUILTIN_LATE + CBUILTIN_RETURN_ADDRESS ||
                                                                         cc->vtop->imm == TAPE_BUILTIN_LATE + CBUILTIN_CPU_SUPPORTS ||
                                                                         cc->vtop->imm == TAPE_BUILTIN_LATE + CBUILTIN_FPCLASSIFY ||
                                                                         cc->vtop->imm == TAPE_BUILTIN_LATE + CBUILTIN_ISFPCLASS ||
                                                                         cc->vtop->imm == TAPE_BUILTIN_LATE + CBUILTIN_ALLOCA_WITH_ALIGN ||
                                                                         cc->vtop->imm == TAPE_BUILTIN_LATE + CBUILTIN_ALLOCA_WITH_ALIGN_UNINITIALIZED ||
                                                                         cc->vtop->imm == TAPE_BUILTIN_LATE + CBUILTIN_DUMP_STRUCT), 0))
                    {
                        // (__builtin_bit_cast is a keyword, TAPE_KW_BIT_CAST, whose call opens in tape_cc_operand_slow.)
                        tape_cc_builtin_open_scan(cc, pos + 1u);
                    }
#if BUSTER_TAPE_DWARF
                    // (A call's frame keeps where its callee was named: the call's row, tape_cc_call.)
                    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(cc->vtop - cc->values), .b = cc->lines[pos], .c = cc->line_files[pos] });
#else
                    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(cc->vtop - cc->values) });
#endif
                    pos += 2;
                    goto *next;
                }
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_LBRACKET:
                operand_ident_lbracket:
                {
                    const void* const next = operand_table[pairs[pos + 2u]];
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_INDEX, .prec = 0 });
                    pos += 2;
                    goto *next;
                }
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_RBRACKET:
                operand_ident_rbracket:
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1u;
                    goto operator_rbracket;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_ASSIGN:
                operand_ident_assign:
                {
                    const uint32_t assign_name = data[pos];
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1u;
                    const void* const next = operand_table[pairs[pos + 1u]];
                    tape_expr_assign(cc, kinds[pos], assign_name);
                    pos += 1u;
                    state = TAPE_EXPR_OPERAND;
                    goto *next;
                }
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_BINARY:
                operand_ident_binary:
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1u;
                    goto operator_binary;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_QUESTION:
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1u;
                    goto operator_question;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_COLON:
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1u;
                    goto operator_colon;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_OTHER:
                operand_ident_other:
                {
                    const void* const next = operator_table[kinds[pos + 1u]];
                    tape_expr_push_ident(cc, kinds + pos, data + pos, false);
                    pos += 1;
                    state = TAPE_EXPR_OPERATOR;
                    goto *next;
                }
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_RPAREN:
                operand_int_rparen:
                    tape_expr_push_int(cc, data[pos]);
                    pos += 1u;
                    goto operator_rparen;
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_COMMA:
                operand_int_comma:
                    tape_expr_push_int(cc, data[pos]);
                    pos += 1u;
                    goto operator_comma;
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_SEMI:
                operand_int_semi:
                    tape_expr_push_int(cc, data[pos]);
                    pos += 1;
                    goto expression_end;
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_RBRACKET:
                operand_int_rbracket:
                    tape_expr_push_int(cc, data[pos]);
                    pos += 1u;
                    goto operator_rbracket;
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_BINARY:
                operand_int_binary:
                    tape_expr_push_int(cc, data[pos]);
                    pos += 1u;
                    goto operator_binary;
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_QUESTION:
                    tape_expr_push_int(cc, data[pos]);
                    pos += 1u;
                    goto operator_question;
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_COLON:
                    tape_expr_push_int(cc, data[pos]);
                    pos += 1u;
                    goto operator_colon;
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_OTHER:
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_ARROW:
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_DOT:
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_LPAREN:
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_LBRACKET:
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_ASSIGN:
                    tape_expr_push_int(cc, data[pos]);
                    pos += 1;
                    state = TAPE_EXPR_OPERATOR;
                    break;
                case BUSTER_TAPE_LEAD_IDENT + TAPE_FOLLOW_END:
                case BUSTER_TAPE_LEAD_INT + TAPE_FOLLOW_END:
                    // The pair isn't whole: more tokens, with the operand kept, and again.
                    cc->pos = pos;
                    if (tape_cc_peek(cc, 1) == TAPE_EOF)
                    {
                        tape_cc_bail(cc, "the unit ends inside an expression");
                        state = TAPE_EXPR_END;
                    }
                    kinds = cc->kinds;
                    pairs = cc->pairs;
                    data = cc->data;
                    pos = cc->pos;
                    break;
                case BUSTER_TAPE_LEAD_SINGLE + 0:
                    cc->pos = pos;
                    tape_cc_refill(cc);
                    kinds = cc->kinds;
                    pairs = cc->pairs;
                    data = cc->data;
                    pos = cc->pos;
                    break;
                case BUSTER_TAPE_LEAD_SINGLE + 1:
                {
                    // Plain grouping `(` fast path: skips noinline tape_cc_open_paren and 4 pointer reloads (#4594).
                    const uint32_t next_k = kinds[pos + 1u];
                    if (__builtin_expect(next_k != TAPE_END && next_k != TAPE_LBRACE && next_k < TAPE_KW_VOID &&
                                         (next_k != TAPE_IDENT || cc->bindings[data[pos + 1u]].kind != TAPE_VALUE_TYPEDEF), 1))
                    {
                        const void* const next = operand_table[pairs[pos + 1u]];
                        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .flags = (uint8_t)((uint32_t)(data[pos] != 0) * BUSTER_TAPE_OP_MACRO) });
                        pos += 1u;
                        goto *next;
                    }
                    cc->pos = pos + 1u;
                    tape_cc_open_paren(cc, data[pos] != 0);
                    kinds = cc->kinds;
                    pairs = cc->pairs;
                    data = cc->data;
                    pos = cc->pos;
                    break;
                }
                case BUSTER_TAPE_LEAD_SINGLE + 2:
                operand_unary:
                {
                    const void* const next = operand_table[pairs[pos + 1u]];
                    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_UNARY, .prec = BUSTER_TAPE_PREC_UNARY, .token = kinds[pos] });
                    pos += 1;
                    goto *next;
                }
                case BUSTER_TAPE_LEAD_SINGLE + 3:
                    // `)` where an operand should be: a call without arguments.
                    if (cc->otop->kind == TAPE_OP_CALL && cc->otop->a == (uint32_t)(cc->vtop - cc->values))
                    {
                        tape_cc_call(cc);
                        pos += 1;
                        state = TAPE_EXPR_OPERATOR;
                    }
                    else
                    {
                        tape_cc_bail(cc, "expected an expression before )");
                        state = TAPE_EXPR_END;
                    }
                    break;
                case BUSTER_TAPE_LEAD_SINGLE + 5:
                {
                    const void* const next = operator_table[kinds[pos + 1u]];
                    TapeValue* const v = cc->vtop + 1;
                    *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = (int64_t)data[pos] };
                    cc->last = BUSTER_TAPE_LAST_BIT_PATTERN;
                    cc->vtop = v;
                    pos += 1;
                    state = TAPE_EXPR_OPERATOR;
                    goto *next;
                }
                default:
                    cc->pos = pos;
                    state = tape_cc_operand_slow(cc, kinds[pos]);
                    kinds = cc->kinds;
                    pairs = cc->pairs;
                    data = cc->data;
                    pos = cc->pos;
                    break;
            }
        }
        // The operator state: after a value that ended with `)`, `]`, a member or a postfix operator.
        while (state == TAPE_EXPR_OPERATOR)
        {
        operator_dispatch:
            switch (kinds[pos])
            {
                case TAPE_RPAREN:
                operator_rparen:
                {
                    const void* const next = operator_table[kinds[pos + 1u]];
                    state = tape_expr_close_paren(cc);
                    pos += state != TAPE_EXPR_END;
                    if (state == TAPE_EXPR_OPERATOR)
                    {
                        goto *next;
                    }
                    break;
                }
                case TAPE_COMMA:
                operator_comma:
                {
                    const void* const next = operand_table[pairs[pos + 1u]];
                    state = tape_expr_comma(cc, mode, pos);
                    pos += state != TAPE_EXPR_END;
                    if (state == TAPE_EXPR_OPERAND)
                    {
                        goto *next;
                    }
                    break;
                }
                case TAPE_ARROW:
                case TAPE_DOT:
                operator_member:
                    // A member is an operand of no operation of its own (#3820): no shape of what it is a member of.
                    cc->last = 0;
                operator_member_after_ident:
                    if (__builtin_expect(kinds[pos + 1u] != TAPE_IDENT, 0))
                    {
                        cc->pos = pos;
                        if (tape_cc_peek(cc, 1) != TAPE_IDENT)
                        {
                            tape_cc_bail(cc, "expected a member's name");
                            state = TAPE_EXPR_END;
                            break;
                        }
                        kinds = cc->kinds;
                        pairs = cc->pairs;
                        data = cc->data;
                        pos = cc->pos;
                    }
                    do
                    {
                        tape_cc_member(cc, cc->vtop, data[pos + 1u], kinds[pos] == TAPE_ARROW);
                        pos += 2;
                    } while ((kinds[pos] == TAPE_ARROW || kinds[pos] == TAPE_DOT) && kinds[pos + 1u] == TAPE_IDENT);
                    goto *operator_table[kinds[pos]];
                case TAPE_LPAREN:
                operator_lparen:
                {
                    const void* const next = operand_table[pairs[pos + 1u]];
#if BUSTER_TAPE_DWARF
                    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(cc->vtop - cc->values), .b = cc->lines[pos], .c = cc->line_files[pos] });
#else
                    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(cc->vtop - cc->values) });
#endif
                    pos += 1;
                    state = TAPE_EXPR_OPERAND;
                    goto *next;
                }
                case TAPE_LBRACKET:
                operator_lbracket:
                {
                    const void* const next = operand_table[pairs[pos + 1u]];
                    // (The base's shape, for a packed member's address, tape_cc_address_packed.)
                    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_INDEX, .prec = 0, .a = cc->last & BUSTER_TAPE_LAST_PACKED });
                    pos += 1;
                    state = TAPE_EXPR_OPERAND;
                    goto *next;
                }
                case TAPE_RBRACKET:
                operator_rbracket:
                {
                    const void* const next = operator_table[kinds[pos + 1u]];
                    state = tape_expr_close_index(cc, kinds[pos + 1u]);
                    pos += state != TAPE_EXPR_END;
                    if (state == TAPE_EXPR_OPERATOR)
                    {
                        goto *next;
                    }
                    break;
                }
                case TAPE_ASSIGN:
                case TAPE_STAR_ASSIGN:
                case TAPE_SLASH_ASSIGN:
                case TAPE_PERCENT_ASSIGN:
                case TAPE_PLUS_ASSIGN:
                case TAPE_MINUS_ASSIGN:
                case TAPE_SHL_ASSIGN:
                case TAPE_SHR_ASSIGN:
                case TAPE_AMP_ASSIGN:
                case TAPE_CARET_ASSIGN:
                case TAPE_PIPE_ASSIGN:
                operator_assign:
                {
                    const void* const next = operand_table[pairs[pos + 1u]];
                    tape_expr_assign(cc, kinds[pos], 0);
                    pos += 1;
                    state = TAPE_EXPR_OPERAND;
                    goto *next;
                }
                case TAPE_STAR:
                case TAPE_SLASH:
                case TAPE_PERCENT:
                case TAPE_PLUS:
                case TAPE_MINUS:
                case TAPE_SHL:
                case TAPE_SHR:
                case TAPE_AMP:
                case TAPE_CARET:
                case TAPE_PIPE:
                case TAPE_LT:
                case TAPE_GT:
                case TAPE_LE:
                case TAPE_GE:
                case TAPE_EQ:
                case TAPE_NE:
                case TAPE_AMPAMP:
                case TAPE_PIPEPIPE:
                operator_binary:
                {
                    const void* const next = operand_table[pairs[pos + 1u]];
                    tape_expr_binary(cc, kinds[pos], data + pos);
                    pos += 1;
                    state = TAPE_EXPR_OPERAND;
                    goto *next;
                }
                case TAPE_QUESTION:
                operator_question:
                    tape_expr_question(cc);
                    pos += 1;
                    state = TAPE_EXPR_OPERAND;
                    break;
                case TAPE_COLON:
                operator_colon:
                    state = tape_expr_colon(cc);
                    pos += state != TAPE_EXPR_END;
                    break;
                case TAPE_INC:
                case TAPE_DEC:
                {
                    // Postfix: the old value is wanted unless the statement ends here.
                    if (__builtin_expect(kinds[pos + 1u] == TAPE_END, 0))
                    {
                        cc->pos = pos;
                        (void)tape_cc_peek(cc, 1);
                        kinds = cc->kinds;
                        pairs = cc->pairs;
                        data = cc->data;
                        pos = cc->pos;
                    }
                    const uint32_t next_k = kinds[pos + 1u];
                    const bool unused = (mode & BUSTER_TAPE_EXPR_DISCARD) != 0 && cc->otop == base && (next_k == TAPE_SEMI || next_k == TAPE_RPAREN || (next_k == TAPE_COMMA && (mode & BUSTER_TAPE_EXPR_NO_COMMA) == 0));
                    tape_cc_incdec(cc, kinds[pos], true, !unused);
                    pos += 1;
                    break;
                }
                case TAPE_RBRACE:
                    // A compound literal's element ends (c_tape_cc.c); anywhere else the expression does.
                    while (cc->otop->prec != 0)
                    {
                        tape_cc_reduce(cc);
                    }
                    if (__builtin_expect(cc->otop->kind == TAPE_OP_PAREN && cc->otop->token == TAPE_LBRACE, 0))
                    {
                        cc->pos = pos;
                        state = tape_cc_compound_next(cc);
                        kinds = cc->kinds;
                        pairs = cc->pairs;
                        data = cc->data;
                        pos = cc->pos;
                    }
                    else
                    {
                        state = TAPE_EXPR_END;
                    }
                    break;
                case TAPE_END:
                    cc->pos = pos;
                    tape_cc_refill(cc);
                    kinds = cc->kinds;
                    pairs = cc->pairs;
                    data = cc->data;
                    pos = cc->pos;
                    break;
                default:
                    state = TAPE_EXPR_END;
                    break;
            }
        }
    }
    // The expression's end: what waits is applied down to the bottom.
expression_end:
    cc->pos = pos;
    while (cc->otop != base && cc->otop > cc->ops)
    {
        if (cc->otop->prec == 0 && cc->bail == NULL)
        {
            const uint32_t frame = cc->otop->kind == TAPE_OP_PAREN ? cc->otop->token : 0u;
            if (frame == TAPE_KW_AUTO_TYPE && kinds[pos] == TAPE_SEMI)
            {
                // An __auto_type's initializer, read ahead in a statement expression, ends (c_tape_typeof.c).
                state = tape_cc_typeof_close(cc, TAPE_SEMI);
                kinds = cc->kinds;
                pairs = cc->pairs;
                data = cc->data;
                pos = cc->pos;
                if (state != TAPE_EXPR_END)
                {
                    goto resume;
                }
            }
            else if ((frame == TAPE_SEMI && kinds[pos] == TAPE_SEMI) || (frame == TAPE_LBRACE && kinds[pos] == TAPE_RBRACE))
            {
                // A statement expression's statement ends (the next one starts, or the expression's value is its last
                // one's), or a compound literal's element does (an operand before `}` comes here as before `;`):
                // c_tape_cc.c. The engine goes on with it.
                state = frame == TAPE_SEMI ? tape_cc_stmt_expr_next(cc, true) : tape_cc_compound_next(cc);
                kinds = cc->kinds;
                pairs = cc->pairs;
                data = cc->data;
                pos = cc->pos;
                if (state != TAPE_EXPR_END)
                {
                    goto resume;
                }
            }
            tape_cc_bail(cc, cc->otop->kind == TAPE_OP_TERNARY ? "a conditional without its colon" : "an expression that ends inside parentheses, brackets or a call");
        }
        if (cc->otop->prec == 0)
        {
            cc->otop -= 1;
        }
        else
        {
            tape_cc_reduce(cc);
        }
    }
    cc->otop = (TapeOp*)base - 1;
}

#endif
