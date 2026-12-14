// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's operations on values (#3743): loads, conversions, stores, the arithmetic and comparison
// operators, addresses and members. Included by c_tape_cc.c. The expression loop (c_tape_expr.c) decides what to do;
// these make the code.
//
// Layout:
//   tape_cc_decay, tape_cc_to_reg, tape_cc_to_xmm, tape_cc_load_into    a value where an instruction needs it
//   tape_cc_to_flags, tape_cc_flags_*                                   conditions and their jumps
//   tape_cc_convert                                                     C's conversions
//   tape_cc_store, tape_cc_copy_record, tape_cc_bitfield_*              assignments
//   tape_cc_binary, tape_cc_unary                                       operators
//   tape_cc_member, tape_cc_deref, tape_cc_address, tape_cc_index       places
//
// A value in a general register of a class of 32 bits or fewer has its upper half zero, and of fewer than 32 its
// bits extended to 32, unless BUSTER_TAPE_VALUE_DIRTY marks it (after a narrowing conversion): the extension is
// made only where a use needs it, so a narrowed value that is only stored costs nothing.

#ifndef BUSTER_C_TAPE_VALUES_C
#define BUSTER_C_TAPE_VALUES_C

#include "buster/compiler/c_tape_types.c"

// Whether the operation being compiled is evaluated where control can reach it (#3820): not in sizeof's or typeof's
// operand, a _Generic's controlling expression or unselected association, an arm or operand a constant condition
// skips, or a statement no path reaches; a constant expression's own operations count (tape_cc_constant enters
// dead code once for its whole expression), and so do a hint's operand's, whose code isn't kept either (TapeCC.hinted,
// #4207). The full pipeline's run-time diagnostics (a shift's count, a division by zero) are quiet where this is false,
// as clang's DiagRuntimeBehavior is.
#define BUSTER_TAPE_LIVE(cc) ((cc)->dead == (cc)->constant + (cc)->hinted)
#define BUSTER_TAPE_EVALUATED(cc) (BUSTER_TAPE_LIVE(cc) & ((cc)->unreachable == 0))

static inline bool tape_cc_evaluated(const TapeCC* cc)
{
    return BUSTER_TAPE_EVALUATED(cc);
}

// Where the full pipeline's run-time diagnostics speak (#3820): where the operation is evaluated, and anywhere in an
// unselected _Generic association, which clang's CFG doesn't hold, so that what it queued there is said even under a
// constant condition that skips it (cc->detached: the associations being read). Not inside an operand that isn't
// evaluated (sizeof's) or a constant expression, where nothing is queued.
static inline bool tape_cc_diagnosed(const TapeCC* cc)
{
    return tape_cc_evaluated(cc) || ((cc->detached != 0) & (cc->unevaluated == 0) & (cc->constant == 0));
}

// What the last operation that made a value was (TapeCC.last, #3820): an assignment, ++ or --, a call of a function
// that is neither const nor pure, or a cast to void has an effect; a call of a warn_unused_result function makes a
// value that must be used, and one of a noreturn function ends what follows it. An operator that makes a value has
// none of these, but && and || have an effect where an operand has, a conditional where an arm has, and a comma
// where its right operand has, as clang's Expr::isUnusedResultAWarning has them.
#define BUSTER_TAPE_LAST_EFFECT 0x01u
#define BUSTER_TAPE_LAST_NORETURN 0x02u
#define BUSTER_TAPE_LAST_MUST_USE 0x04u
// And for a constant's conversion into a bit-field: unary - or ~ made the value (through parentheses), whose significant
// bits then count (tape_cc_conversion_check).
#define BUSTER_TAPE_LAST_SIGN_BITS 0x08u
// The operator's shape, for clang's warnings of a precedence the source may not mean (#3820): a comparison, a bitwise
// operator, a relational one among them, + or -, a plain assignment, and `!x` of a value not known to be a truth (each
// without parentheses around it); a value known to be one, 0 or 1 (a comparison's, a logical operator's, a `!`'s, and
// unary + and an assignment of one, through parentheses too); an ==
// whose left operand is an object, and that == in parentheses (BUSTER_TAPE_LAST_PAREN_EQ, as tape_expr_close_paren
// makes it).
#define BUSTER_TAPE_LAST_COMPARE 0x10u
#define BUSTER_TAPE_LAST_BITWISE 0x20u
#define BUSTER_TAPE_LAST_NOT 0x40u
#define BUSTER_TAPE_LAST_TRUTH 0x80u
#define BUSTER_TAPE_LAST_ASSIGN 0x100u
#define BUSTER_TAPE_LAST_ADDITIVE 0x200u
#define BUSTER_TAPE_LAST_EQ_OBJECT 0x400u
#define BUSTER_TAPE_LAST_PAREN_EQ 0x800u
#define BUSTER_TAPE_LAST_RELATIONAL 0x1000u
#define BUSTER_TAPE_LAST_CAST 0x2000u    // a cast's value, which no == compares as an object
// `&x` of anything but an element or a weak symbol: an address clang knows isn't null, as an array's or a function's
// designator is (tape_cc_designator_known). A truth, a _Bool and a comparison with null of one warn.
#define BUSTER_TAPE_LAST_ADDRESS 0x4000u
// A value whose truth clang knows whatever runs: a conditional whose arms are nonzero integer constants, a shift of 0
// (-Wtautological-constant-compare where it is a truth).
#define BUSTER_TAPE_LAST_CONSTANT_TRUTH 0x8000u
// A cast to a wider floating type from a float or a double (#3820): an == of it with a constant of the cast's type is
// clang's -Wliteral-range where the constant isn't exact in the cast's operand's type (tape_cc_float_cast_compare).
#define BUSTER_TAPE_LAST_FROM_FLOAT 0x10000u
#define BUSTER_TAPE_LAST_FROM_DOUBLE 0x20000u
// An assignment, ++ or -- made the value (through parentheses): where it is a full expression's value and the
// expression's only modification, nothing in it can be -Wunsequenced's (BUSTER_TAPE_SEQ_END, c_tape_sequence.c).
#define BUSTER_TAPE_LAST_MODIFIED 0x40000u
#define BUSTER_TAPE_LAST_MODIFIED_SHIFT 18u
_Static_assert(BUSTER_TAPE_LAST_MODIFIED == 1u << BUSTER_TAPE_LAST_MODIFIED_SHIFT, "the shift finds the bit");
#define BUSTER_TAPE_LAST_SIZEOF 0x80000u
#define BUSTER_TAPE_LAST_NULL_CHAR 0x100000u
#define BUSTER_TAPE_LAST_SIZEOF_OBJECT 0x200000u
// `&` of a packed record's member whose type wants more alignment than packing gives (#4109, tape_cc_address_packed):
// clang's -Waddress-of-packed-member wherever the address is an operator's operand, but a cast's to an integer or to
// a pointer to bytes or void, or is converted to a pointer type the member's isn't (which its packed view leaves for).
#define BUSTER_TAPE_LAST_PACKED 0x400000u
// An integer constant written in hexadecimal, octal or binary (BUSTER_TAPE_NUMBER_BIT_PATTERN, a TAPE_INT_PATTERN token
// or a number marked so), through parentheses and a comma's right operand but no operator: its conversion to a signed type of as many bits as it needs is quiet, as
// clang's is (tape_cc_conversion_check).
#define BUSTER_TAPE_LAST_BIT_PATTERN 0x800000u
// A comma operator made the value (tape_expr_close_paren), through parentheses but no operator: clang checks a comma's
// right operand's conversion at the comma, so it is no brace's own element (BUSTER_TAPE_LAST_LISTED).
#define BUSTER_TAPE_LAST_COMMA 0x1000000u
// No operation's mark: an initializer's store adds it to the shape it checks a value of (#4514) where the value is a
// brace's own element, one whose list is written in braces (a scalar object's too). clang's isSameWidthConstantConversion
// is quiet for a character target where the conversion's context is a `{`, which a list's element is checked in; the
// implicit list of an elided brace starts at its first element, and a designator's sub-object's at the designator.
#define BUSTER_TAPE_LAST_LISTED 0x2000000u
// An array decayed to a pointer by + or - inside an unevaluated operand: checked at sizeof's reduction (#4333) so
// subexpressions like sizeof((buf + N - n)[0]) don't trigger a false -Wsizeof-array-decay.
#define BUSTER_TAPE_LAST_ARRAY_DECAY 0x4000000u
#define BUSTER_TAPE_LISTED(braced) ((uint32_t)(braced) * BUSTER_TAPE_LAST_LISTED)
// Unary + made the value (through parentheses): an operation, so that a 0 it made is no literal null pointer constant,
// clang's -Wnon-literal-null-conversion where it is made a pointer (#4584), as a 0 that - or ~ made is.
#define BUSTER_TAPE_LAST_UNARY_PLUS 0x20000000u
// A constant conditional's skipped arm was a floating constant an integer doesn't hold (`1 ? 0 : 1.5`): clang checks
// each arm's conversion to the conditional's target, -Wliteral-conversion where that is an integer (#4727).
#define BUSTER_TAPE_LAST_SKIPPED_FRACTION 0x40000000u
// A binary operator or a conditional made the value, through parentheses: a 0 it made is no literal null pointer
// constant, clang's -Wnon-literal-null-conversion where it is made a pointer (#4727: `int *x = (1 - 1);`).
#define BUSTER_TAPE_LAST_MADE 0x80000000u
// The -Wall variant's (#4250, c_tape_wall.c): a << made the value, through parentheses, which a truth's operand is
// -Wint-in-bool-context's. 0, and so no shape, in the other units.
// And a | of one nonzero constant, through parentheses too: clang's look at a truth's operand passes over them, as under
// ! and as a logical operator's operand (#4731).
#if BUSTER_TAPE_WALL
#define BUSTER_TAPE_LAST_WALL_SHIFT 0x10000000u
#define BUSTER_TAPE_LAST_WALL_OR 0x8000000u
#else
#define BUSTER_TAPE_LAST_WALL_SHIFT 0u
#define BUSTER_TAPE_LAST_WALL_OR 0u
#endif
// Whether a statement's condition (an if's, a while's, a do's, a for's) is a plain assignment, or an == in parentheses
// whose left operand is an object: clang's -Wparentheses and -Wparentheses-equality, which leave the unit (#3820).
#define BUSTER_TAPE_CONDITION_QUESTIONED(cc) (((cc)->last & (BUSTER_TAPE_LAST_ASSIGN | BUSTER_TAPE_LAST_PAREN_EQ)) != 0)
#define BUSTER_TAPE_CONDITION_QUESTIONED_REASON "a condition that is an assignment, or an == in parentheses (-Wparentheses, -Wparentheses-equality)"

// What parentheses keep: the effects, a constant's sign bits (unless a comma is the value inside them), its spelling as
// a bit pattern (a comma's too: clang's check of a conversion looks at a comma's right operand), a comma's mark, the
// truth.
#define BUSTER_TAPE_LAST_THROUGH_PARENS (BUSTER_TAPE_LAST_EFFECT | BUSTER_TAPE_LAST_NORETURN | BUSTER_TAPE_LAST_MUST_USE | BUSTER_TAPE_LAST_SIGN_BITS | BUSTER_TAPE_LAST_TRUTH | \
                                         BUSTER_TAPE_LAST_CAST | BUSTER_TAPE_LAST_ADDRESS | BUSTER_TAPE_LAST_CONSTANT_TRUTH | BUSTER_TAPE_LAST_FROM_FLOAT | \
                                         BUSTER_TAPE_LAST_FROM_DOUBLE | BUSTER_TAPE_LAST_MODIFIED | BUSTER_TAPE_LAST_PACKED | BUSTER_TAPE_LAST_BIT_PATTERN | \
                                         BUSTER_TAPE_LAST_COMMA | BUSTER_TAPE_LAST_ARRAY_DECAY | BUSTER_TAPE_LAST_WALL_SHIFT | BUSTER_TAPE_LAST_UNARY_PLUS | \
                                         BUSTER_TAPE_LAST_WALL_OR | BUSTER_TAPE_LAST_SKIPPED_FRACTION | BUSTER_TAPE_LAST_MADE)

// Whether a value an expression statement or a comma's left operand discards is the full pipeline's -Wunused-value (an
// operation without an effect) or -Wunused-result (a warn_unused_result call's) where it is evaluated, which leaves
// the unit to the full pipeline: one test at each, without a branch inside. (A volatile object's read, which is quiet,
// and an expression a macro's body wrote, which is too, leave the unit as well: the path keeps neither.) Code no path
// reaches and an arm a constant skips are asked too, but in sizeof's or typeof's operand, for what clang says there:
// -Wunused-result (a warn_unused_result call's mark) and -Wunused-comparison (a truth: wider, a `!` or a logical
// operator's too), which don't depend on reachability (#4728). Its plain -Wunused-value, `c + 1;`, does; a pure or const
// callee's doesn't, but its shape is an operation's, so that one stays a gap there.
#define BUSTER_TAPE_DISCARDED(cc)                                                                                          \
    ((((cc)->last & (BUSTER_TAPE_LAST_EFFECT | BUSTER_TAPE_LAST_MUST_USE)) != BUSTER_TAPE_LAST_EFFECT) &&                 \
     (BUSTER_TAPE_EVALUATED(cc) || ((cc)->unevaluated == 0 && ((cc)->last & (BUSTER_TAPE_LAST_MUST_USE | BUSTER_TAPE_LAST_TRUTH)) != 0)))

// The vectors' (c_tape_vector.c, later in the unit): each is reached from a branch that refused a vector before.
static bool tape_cc_vector_binary(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b);
static bool tape_cc_vector_unary(TapeCC* cc, uint32_t token, TapeValue* v);
static bool tape_cc_vector_index(TapeCC* cc, TapeValue* a, TapeValue* i, uint32_t ci);
static bool tape_cc_vector_cast(TapeCC* cc, TapeValue* v, uint32_t to_type);
static void tape_cc_vector_arg_load(TapeCC* cc, TapeValue* v, uint32_t reg);
static void tape_cc_vector_result(TapeCC* cc, uint32_t type, int32_t slot);
static void tape_cc_vector_param(TapeCC* cc, uint32_t type, uint32_t reg, int32_t slot);
static void tape_cc_vector_return(TapeCC* cc, TapeValue* v);
static TapeValue tape_cc_builtin_vector(TapeCC* cc, uint32_t builtin, TapeValue* args, uint32_t argc);
static void tape_cc_vector_builtins_bind(TapeCC* cc);
static uint32_t tape_cc_vector_make(TapeCC* cc, uint32_t element, uint32_t bytes);
static bool tape_cc_x86_bind(TapeCC* cc, TapeValue* v, uint32_t ident);
static void tape_cc_vector_literal(TapeCC* cc, TapeValue* value);
static void tape_cc_vector_declared(TapeCC* cc, uint32_t name, uint32_t type, bool known, bool is_static);
static TapeValue tape_cc_builtin_row(TapeCC* cc, uint32_t index, TapeValue* args, uint32_t argc, uint32_t ice);
static bool tape_cc_record_holds_vector_walk(const TapeCC* cc, uint32_t type);
// How a record that holds a vector is passed and returned (tape_cc_vector_record, c_tape_vector.c): in memory, in a
// way the path leaves, or whole in a vector register (the vector's bytes: 16, 32 or 64).
#define BUSTER_TAPE_VECTOR_RECORD_MEMORY 0u
#define BUSTER_TAPE_VECTOR_RECORD_OTHER 1u
static uint32_t tape_cc_vector_record(const TapeCC* cc, uint32_t type);

// How a record that is a vector or holds one is passed: the vector's bytes, or one of the two above.
static inline uint32_t tape_cc_vector_passed(const TapeCC* cc, uint32_t type)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    return record->kind == TAPE_TYPE_VECTOR ? record->size : tape_cc_vector_record(cc, type);
}
static void tape_cc_target_call(TapeCC* cc, uint32_t sym, const TapeValue* args, uint32_t argc, const uint32_t* params, uint32_t param_count, uint32_t result_type);

// Whether a record holds a vector (tape_cc_record_holds_vector_walk), cached on TapeType.vector_state once complete
// so repeated by-value String8/struct calls never re-walk the member tree (#3743).
static inline bool tape_cc_record_holds_vector(const TapeCC* cc, uint32_t type)
{
    bool holds = false;
    if (__builtin_expect(cc->vectors_made != 0, 0))
    {
        TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint8_t state = record->vector_state;
        if (__builtin_expect(state != 0, 1))
        {
            holds = state == 2u;
        }
        else
        {
            holds = tape_cc_record_holds_vector_walk(cc, type);
            if ((record->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0)
            {
                tape_cc_note_type_mutated((TapeCC*)cc, type >> BUSTER_TAPE_TYPE_SHIFT);
                record->vector_state = holds ? 2u : 1u;
            }
        }
    }
    return holds;
}

// Whether a function's record result comes back in memory the caller gives, its address in rdi: a record of memory's
// class that isn't a vector, nor one a vector register returns whole (tape_cc_vector_record, #4252).
static inline bool tape_cc_result_in_memory(const TapeCC* cc, uint32_t result_type)
{
    const TapeType* const record = cc->types + (result_type >> BUSTER_TAPE_TYPE_SHIFT);
    // (A record of long doubles alone, memory's as an argument, comes back on the x87 stack: #4252.)
    return record->abi == BUSTER_TAPE_ABI_MEMORY && record->kind != TAPE_TYPE_VECTOR && (record->flags & BUSTER_TAPE_TYPE_X87) == 0 &&
           !(tape_cc_record_holds_vector(cc, result_type) && tape_cc_vector_record(cc, result_type) >= 16u);
}

#define BUSTER_TAPE_VALUE_DIRTY 0x01u
// (A 128-bit integer in a register or a constant is extended by its sign with BUSTER_TAPE_VALUE_WIDE_SIGNED, c_tape_x86.c.)
// A 128-bit constant its 64 bits extended either way don't hold (#3820): its imm is its entry in the long double
// constants' pool (TapeCC.f80_values, never the first), whose 16 bytes hold its low half, then its high one. (A
// constant's other flags above WIDE_SIGNED are never read: BUSTER_TAPE_VALUE_ARMS is a conditional's.)
#define BUSTER_TAPE_VALUE_WIDE_POOL 0x04u
// A character literal's value, until an operator makes another value of it: a character pointer added to it is
// -Wstring-plus-char's (#4729). Bit 3 of a constant's flags (never a FLAGS value's, whose bits 2-7 are a
// conditional's arms, below); cleared where the value stops being the literal (a parenthesis, a cast, a unary or
// binary operator's result, a comma's or a conditional's value, a _Generic's chosen arm's).
#define BUSTER_TAPE_VALUE_CHAR 0x08u

// A 128-bit constant's halves (`v` an IMM of a 128-bit class).
static inline void tape_cc_wide_halves(const TapeCC* cc, const TapeValue* v, uint64_t* low, uint64_t* high)
{
    if (__builtin_expect((v->flags & BUSTER_TAPE_VALUE_WIDE_POOL) != 0, 0))
    {
        const uint8_t* const entry = (const uint8_t*)(cc->f80_values + ((uint64_t)v->imm < cc->f80_count ? (uint64_t)v->imm : 0u));
        memcpy(low, entry, 8);
        memcpy(high, entry + 8, 8);
    }
    else
    {
        *low = (uint64_t)v->imm;
        *high = (v->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) != 0 && v->imm < 0 ? UINT64_MAX : 0u;
    }
}

// `v` made the 128-bit constant of halves `low` and `high`: its 64 bits extended where they hold it, else a pool entry.
static void tape_cc_wide_constant(TapeCC* cc, TapeValue* v, uint64_t low, uint64_t high)
{
    v->kind = TAPE_VALUE_IMM;
    v->reg = 0;
    v->index = 0;
    if (high == 0 || (high == UINT64_MAX && (int64_t)low < 0))
    {
        v->imm = (int64_t)low;
        v->flags = (uint8_t)(high != 0 ? BUSTER_TAPE_VALUE_WIDE_SIGNED : 0u);
    }
    else if (cc->f80_count >= cc->f80_capacity)
    {
        tape_cc_bail(cc, "more 128-bit and long double constants than the path keeps");
        v->imm = 0;
        v->flags = 0;
    }
    else
    {
        uint8_t* const entry = (uint8_t*)(cc->f80_values + cc->f80_count);
        memcpy(entry, &low, 8);
        memcpy(entry + 8, &high, 8);
        v->imm = (int64_t)cc->f80_count;
        v->flags = BUSTER_TAPE_VALUE_WIDE_POOL;
        cc->f80_count += 1u;
    }
}

// Condition codes past the instruction set's: a condition known at compile time, in a FLAGS value.
// The general classes whose store is one instruction without a prefix: every one but _Bool (a conversion) and the
// 16-bit ones (an operand-size prefix).
#define BUSTER_TAPE_CLASSES_PLAIN_STORE (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U32) | \
                                         BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR))

#define BUSTER_TAPE_CC_TRUE 16u
#define BUSTER_TAPE_CC_FALSE 17u

// A condition's constant (TapeCC.condition), and what a control remembers of the statements' reachability (its flags,
// #3820): whether no path reached the statement, the condition's constant, and whether an if's first branch ended where
// no path goes on.
#define BUSTER_TAPE_CONDITION_NONE 0u
#define BUSTER_TAPE_CONDITION_TRUE 1u
#define BUSTER_TAPE_CONDITION_FALSE 2u
#define BUSTER_TAPE_REACH_ENTRY 1u
#define BUSTER_TAPE_REACH_CONDITION_SHIFT 1u
#define BUSTER_TAPE_REACH_THEN 8u
// An if without braces around its body whose body (through loops without braces) ends in an if with an else: if it
// has no else itself, clang asks whether that else was its (-Wdangling-else, #3820).
#define BUSTER_TAPE_CONTROL_DANGLING 0x10u
// A reached while or for whose condition is constant and false, or an if whose constant condition clang doesn't fold
// (tape_cc_condition): clang's code keeps the branch the reachability above calls reached by no path (a branch on the
// constant still goes there; #4590, TapeCC.unreached_kept).
#define BUSTER_TAPE_REACH_KEPT 0x20u
// A switch whose condition the path folded to a constant (TapeControl.constant): at its end, no case matching
// it and no default is clang's no-case warning (#4744), which leaves the unit where the command prints it.
#define BUSTER_TAPE_CONTROL_SWITCH_CONSTANT 0x40u

// The constant a condition's value is, as tape_cc_to_flags left it (BUSTER_TAPE_CONDITION_*).
#define BUSTER_TAPE_CONDITION_CONSTANT(v) ((uint32_t)((v)->reg == BUSTER_TAPE_CC_TRUE) | ((uint32_t)((v)->reg == BUSTER_TAPE_CC_FALSE) << 1))
_Static_assert(BUSTER_TAPE_CONDITION_TRUE == 1u && BUSTER_TAPE_CONDITION_FALSE == 2u, "a condition's constant is its two tests' bits");


static inline int64_t tape_imm_normalize(uint32_t cls, int64_t value)
{
    int64_t result = value;
    switch (cls)
    {
        case TAPE_CLASS_I8: result = (int8_t)value; break;
        case TAPE_CLASS_U8: result = (uint8_t)value; break;
        case TAPE_CLASS_I16: result = (int16_t)value; break;
        case TAPE_CLASS_U16: result = (uint16_t)value; break;
        case TAPE_CLASS_I32: result = (int32_t)value; break;
        case TAPE_CLASS_U32: result = (uint32_t)value; break;
        case TAPE_CLASS_BOOL: result = value != 0; break;
        default: break;
    }
    return result;
}

// Whether the floating-point operations being compiled run in the environment the program sees (#4248): under
// FENV_ACCESS ON or strict exceptions (tape_cc_pragma_fp's state), outside a constant expression, whose operations are
// translation time's (nearest rounding, no exceptions). There the path folds no floating operation or conversion, as
// the full pipeline doesn't fold its environment-sensitive values (check_action_fp_environment), and an ordered
// comparison is a signaling one (comis, fcomi), as clang's strict comparison is; a floating constant's truth leaves.
static inline bool tape_cc_fp_runtime(const TapeCC* cc)
{
    return __builtin_expect((cc->bindings[BUSTER_TAPE_FP_SLOT].imm & (BUSTER_TAPE_FP_ENV | BUSTER_TAPE_FP_STRICT)) != 0, 0) && cc->constant == 0;
}

// The class #pragma clang fp eval_method evaluates a floating operation in (#4248, tape_cc_pragma_fp's state): 0 for
// the source's (each operation in its operands' type), TAPE_CLASS_F64 for double's (a float's as a double's) or
// TAPE_CLASS_F80 for extended's (a float's and a double's as a long double's). As clang's Sema has it, the operands of
// an arithmetic operator, a comparison, a unary + or -, a conditional's arms and a compound assignment's right operand
// are promoted to it, its type is the result's, and a variadic argument that is a double is then passed as a long
// double (a float still as a double); ++, --, an assignment, a cast and a call's argument for a parameter aren't. Constant expressions too.
static inline uint32_t tape_cc_fp_eval(const TapeCC* cc)
{
    const uint32_t state = (uint32_t)cc->bindings[BUSTER_TAPE_FP_SLOT].imm;
    return (state & BUSTER_TAPE_FP_EVAL_EXTENDED) != 0 ? TAPE_CLASS_F80 : ((state & BUSTER_TAPE_FP_EVAL_DOUBLE) != 0 ? TAPE_CLASS_F64 : 0u);
}

// Where __builtin_constant_p's argument is compiled into kept code in the program's environment (#4248, TapeCC.fp_query),
// a floating operation of two constants folds where clang's constant evaluator folds it there (ExprConstant's
// handleFloatFloatBinOp): an ordered comparison; an operation whose result is a NaN (undefined behavior, which its fold passes);
// one whose status is OK, an exact result in range or one an infinite operand gives, which raises no flag and no
// rounding mode changes (checkFloatingPointResult). Exactness is read from the operation's error, not the host's flags:
// a sum's by its two-sum, a product's and a quotient's by a fused multiply-add. A float's operands make an exact
// double product, and the double quotient's error is never small enough to round; a double's product or quotient
// near the subnormal range, where that error could round away, is one the path can't tell, and it leaves.
static __attribute__((noinline, cold)) bool tape_fp_exact(TapeCC* cc, uint32_t token, uint32_t cls, double x, double y)
{
    const double tiny = 0x1p-900;
    const bool f64 = cls != TAPE_CLASS_F32;
    const double addend = token == TAPE_MINUS ? -y : y;
    const double r = token == TAPE_STAR ? x * y : (token == TAPE_SLASH ? x / y : x + addend);
    const bool zero_operand = token == TAPE_SLASH ? x == 0.0 : (x == 0.0 || y == 0.0);
    bool exact = true;
    if (token >= TAPE_LT && token <= TAPE_NE)
    {
        // (An unordered comparison doesn't fold where the environment is the program's.)
        exact = x == x && y == y;
    }
    else if (r != r || !__builtin_isfinite(x) || !__builtin_isfinite(y))
    {
        exact = true;
    }
    else if (!__builtin_isfinite(r))
    {
        // (An overflow, or a division by zero.)
        exact = false;
    }
    else if (token == TAPE_PLUS || token == TAPE_MINUS)
    {
        const double part = r - x;
        exact = (x - (r - part)) + (addend - part) == 0.0;
    }
    else if (zero_operand || r == 0.0)
    {
        // (A zero's product or quotient is exact; any other that is zero underflowed.)
        exact = zero_operand;
    }
    else if (token == TAPE_STAR)
    {
        if (f64 && __builtin_fabs(r) < tiny)
        {
            tape_cc_bail(cc, "a tiny double product in __builtin_constant_p's argument under FENV_ACCESS or strict exceptions");
        }
        exact = !f64 || __builtin_fma(x, y, -r) == 0.0;
    }
    else
    {
        if (f64 && (__builtin_fabs(r) < tiny || __builtin_fabs(x) < tiny))
        {
            tape_cc_bail(cc, "a tiny double quotient in __builtin_constant_p's argument under FENV_ACCESS or strict exceptions");
        }
        exact = __builtin_fma(r, y, -x) == 0.0;
    }
    exact = exact && (f64 || r != r || (double)(float)r == r || (token >= TAPE_LT && token <= TAPE_NE));
    cc->fp_folded |= (uint32_t)exact;
    return exact;
}

// A constant's conversion there (as tape_fp_exact): to an integer or a _Bool always folds (HandleFloatToIntCast checks
// no status; a value out of range leaves, as it does elsewhere); a float's to a double, and a double's to a float that
// holds it, a NaN or an infinity among them; an integer's whose significant bits the type's mantissa holds.
static __attribute__((noinline, cold)) bool tape_fp_convert_exact(TapeCC* cc, int64_t imm, uint32_t from, uint32_t to)
{
    bool exact = true;
    if (!tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
    {
        exact = true;
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT))
    {
        double value;
        memcpy(&value, &imm, 8);
        exact = to == TAPE_CLASS_F64 || value != value || (double)(float)value == value;
    }
    else
    {
        const bool from_unsigned = from == TAPE_CLASS_U64 || from == TAPE_CLASS_PTR;
        const uint64_t magnitude = from_unsigned || imm >= 0 ? (uint64_t)imm : 0u - (uint64_t)imm;
        const uint32_t bits = magnitude == 0 ? 0u : 64u - (uint32_t)__builtin_clzll(magnitude) - (uint32_t)__builtin_ctzll(magnitude);
        exact = bits <= (to == TAPE_CLASS_F64 ? 53u : 24u);
    }
    cc->fp_folded |= (uint32_t)exact;
    return exact;
}

static inline double tape_imm_double(int64_t bits)
{
    double value;
    memcpy(&value, &bits, 8);
    return value;
}

static inline int64_t tape_double_imm(double value)
{
    int64_t bits;
    memcpy(&bits, &value, 8);
    return bits;
}

// A floating constant of class `cls` as a float (#4252): its double narrowed, but a float's NaN (`cls` F32) by its bits
// as they are, so that a signaling one (__builtin_nansf's, kept as the double that widens it) stays signaling, as
// clang's float is. A double's NaN a conversion narrows is quieted, as clang's APFloat converts one.
static inline float tape_imm_float(uint32_t cls, int64_t bits)
{
    const double value = tape_imm_double(bits);
    const uint64_t raw = (uint64_t)bits;
    const uint32_t significand = (uint32_t)(raw >> 29) & UINT32_C(0x7fffff);
    const uint32_t kept = ((uint32_t)(raw >> 32) & UINT32_C(0x80000000)) | UINT32_C(0x7f800000) | (significand != 0 ? significand : UINT32_C(0x400000));
    float nan = 0;
    memcpy(&nan, &kept, sizeof(nan));
    return cls == TAPE_CLASS_F32 && value != value ? nan : (float)value;
}

// A float's constant converted to a double (#4252): a NaN quieted, as clang's APFloat converts a signaling one.
static inline int64_t tape_imm_quiet(int64_t bits)
{
    const double value = tape_imm_double(bits);
    return value != value ? (int64_t)((uint64_t)bits | (UINT64_C(1) << 51)) : bits;
}

// Whether a floating constant truncates to an integer of the class without the host's conversion being undefined (#4297):
// a NaN, an infinity or a value past the target's range is left to the full pipeline. The bounds are exact in a double:
// 2^63 and 2^64 are representable, and no double lies between -2^63 - 1 and -2^63, so the signed low bound is -2^63
// itself. An unsigned 64-bit target takes (-1, 2^64): a value in (-1, 0) truncates to 0.
static inline bool tape_double_truncates(uint32_t cls, double value)
{
    bool fits = false;
    if (cls == TAPE_CLASS_U64 || cls == TAPE_CLASS_PTR)
    {
        fits = value > -1.0 && value < 0x1p64;
    }
    else
    {
        fits = value >= -0x1p63 && value < 0x1p63;
    }
    return fits;
}

// The kinds an address is in where clang knows it isn't null: an object's or a function's address, an array's, or one a
// member's offset moved (`&p->m`, `p->array`, and conservatively any pointer plus a constant). A string literal's is
// one too, and a weak symbol's isn't (#3820).
#define BUSTER_TAPE_KINDS_ADDRESS (BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_ADDR_LOCAL) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_ADDR_GLOBAL) | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_REG_DISP))

// (A wide literal's, L"...", is in .rodata, by that section's symbol: no named object's, #4729.)
static inline bool tape_cc_string_address(const TapeCC* cc, const TapeValue* v)
{
    return v->kind == TAPE_VALUE_ADDR_GLOBAL && (v->sym == cc->compiled->section_syms[TAPE_SECTION_STRINGS] || v->sym == cc->compiled->section_syms[TAPE_SECTION_RODATA]);
}

// Whether an address clang knows isn't null (BUSTER_TAPE_KINDS_ADDRESS) is one it warns of as a truth or against a
// null pointer constant: not a string literal's, not a weak symbol's.
static bool tape_cc_address_known(const TapeCC* cc, const TapeValue* v)
{
    return ((BUSTER_TAPE_KINDS_ADDRESS >> v->kind) & 1u) != 0 && !tape_cc_string_address(cc, v) &&
           !(v->kind == TAPE_VALUE_ADDR_GLOBAL && (cc->compiled->syms[v->sym].flags & BUSTER_TAPE_SYM_WEAK) != 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// Constants' implicit conversions (#3820). The full pipeline warns where one changes a constant's value:
// -Wconstant-conversion (an integer the target's range doesn't hold, by clang's IntRange: a non-negative value that
// needs fewer bits than the target, or as many where target or source is unsigned, is quiet, and a negative one no
// wider in signed bits than the target), -Wimplicit-const-int-float-conversion (an integer the floating type doesn't
// hold exactly), -Wliteral-conversion (a floating literal made an integer it isn't exactly, or one out of range, or a
// _Bool from other than 0 or 1) and -Wbitfield-constant-conversion (a constant a bit-field doesn't hold, where unary
// - or ~ made it, by its significant bits). A conditional's arms are each converted (clang's CheckConditionalOperator):
// its constant ones ride on its value as a summary, BUSTER_TAPE_VALUE_ARMS. The path leaves such units to the full
// pipeline, more often than it must: a floating constant that is no literal (`int i = 2.5 * 2`), a conditional's arm
// near a width's edge (`char c = x ? 0xe2 : 0`), and an assignment's value (`char c = i = 300`). A same-width constant
// written in hex, octal or binary (`signed char c = 0xff`), which clang keeps quiet as a bit pattern, is quiet here too
// (BUSTER_TAPE_LAST_BIT_PATTERN), and so is any same-width constant a brace's own plain or signed char element is given
// (`signed char t[] = { 226 }`, BUSTER_TAPE_LAST_LISTED).

// Whether `type` is a plain, signed or unsigned char, clang's isCharType: no pointer, and no enum's (an enum with a
// fixed type has a handle of its own, BUSTER_TAPE_ENUM_HANDLE).
static inline bool tape_cc_character_type(uint32_t type)
{
    return ((type >> BUSTER_TAPE_TYPE_SHIFT) - TAPE_BASIC_CHAR <= TAPE_BASIC_UCHAR - TAPE_BASIC_CHAR) & ((type & BUSTER_TAPE_TYPE_DEPTH) == 0);
}

// The class whose range (tape_conversion_low, tape_conversion_high) holds the constants an entry of `type`, of class
// `cls`, takes quietly: a brace's own plain or signed char element (`listed`) takes unsigned char's, -128 to 255, as
// tape_cc_conversion_check finds with BUSTER_TAPE_LAST_LISTED; any other its own class's.
_Static_assert(TAPE_CLASS_U8 == TAPE_CLASS_I8 + 1, "an unsigned char's class follows a signed char's");
static inline uint32_t tape_cc_entry_range(uint32_t cls, uint32_t type, bool listed)
{
    return cls + (uint32_t)((cls == TAPE_CLASS_I8) & listed & tape_cc_character_type(type));
}

// A conditional's constant arms, in its value's flags above DIRTY and WIDE_SIGNED. Bits 2-5, a step: up to 10, the most
// bits a non-negative integer arm needs, by steps at the targets' widths, with its type's signedness where it fills one;
// from 11, a floating arm other than 0 or 1 is there too, beside integer arms of at most 16, 32 or 64 bits (11, 12, 14)
// or small ones (15). Bits 6-7: the most signed bits a negative arm has, up to 8, 16, 32 or 64. Small arms have
// neither: every target holds them. A use that reads any flag as DIRTY extends the value again, which is never wrong.
#define BUSTER_TAPE_VALUE_ARMS 0xfcu
// A 128-bit conditional's constant arms (#4252, tape_cc_wide_arms), which the summary's steps, at most 64 bits, can't
// say: its value in memory keeps only that it has some, in a bit no other mark of a value in memory has.
#define BUSTER_TAPE_VALUE_WIDE_ARMS 0x08u
#define BUSTER_TAPE_ARMS_POSITIVE(flags) (((flags) >> 2) & 15u)
#define BUSTER_TAPE_ARMS_NEGATIVE(flags) (((flags) >> 6) & 3u)
#define BUSTER_TAPE_ARMS_STEP_FLOATING 11u
#define BUSTER_TAPE_ARMS_STEP_FLOAT 15u

// Each step's most bits a non-negative integer arm needs, and whether its type is signed (a signed type's step follows
// an unsigned one's of as many bits).
static const uint8_t tape_arms_step_bits[16] = { 7, 8, 8, 15, 16, 16, 31, 32, 32, 63, 64, 16, 32, 64, 64, 7 };
static const uint8_t tape_arms_step_signed[16] = { 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0 };
static const uint8_t tape_arms_negative_bits[4] = { 8, 16, 32, 64 };

// An integer constant's bits, by the value its class gives it: a non-negative one's (0 for 0), a negative one's signed
// bits (its sign included). A 128-bit one is its 64 bits extended (BUSTER_TAPE_VALUE_WIDE_SIGNED): an unsigned one
// extended by a sign needs all 128.
static __attribute__((noinline, cold)) uint32_t tape_imm_bits_pool(const TapeCC* cc, uint32_t cls, const TapeValue* v, bool* negative);

static uint32_t tape_imm_bits(const TapeCC* cc, uint32_t cls, const TapeValue* v, bool* negative)
{
    if (__builtin_expect((v->flags & BUSTER_TAPE_VALUE_WIDE_POOL) != 0 && tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128), 0))
    {
        return tape_imm_bits_pool(cc, cls, v, negative);
    }
    const int64_t value = tape_imm_normalize(cls, v->imm);
    const bool extended = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128) && (v->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) != 0 && value < 0;
    *negative = (tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) && value < 0) || (extended && cls == TAPE_CLASS_I128);
    uint32_t bits = 0;
    if (*negative)
    {
        bits = 64u - (uint32_t)__builtin_clrsbll(value);
    }
    else if (extended)
    {
        bits = 128u;
    }
    else if (value != 0)
    {
        bits = 64u - (uint32_t)__builtin_clzll((uint64_t)value);
    }
    return bits;
}

// tape_imm_bits of a pool's 128-bit constant (BUSTER_TAPE_VALUE_WIDE_POOL), which needs more than 64 bits.
static __attribute__((noinline, cold)) uint32_t tape_imm_bits_pool(const TapeCC* cc, uint32_t cls, const TapeValue* v, bool* negative)
{
    uint64_t low = 0;
    uint64_t high = 0;
    tape_cc_wide_halves(cc, v, &low, &high);
    *negative = cls == TAPE_CLASS_I128 && (int64_t)high < 0;
    // A negative value's signed bits, its sign's among them; a non-negative one's bits. (The high half isn't the low
    // one's extension, or the 64 bits would hold the value: its own bits count.)
    return *negative ? 128u - (uint32_t)__builtin_clrsbll((int64_t)high) : 128u - (uint32_t)__builtin_clzll(high);
}

// Whether `v` reads a const object whose value clang may fold in an implicit conversion's check (#4584): an initialized
// local's (BUSTER_TAPE_LOCAL_CONST_KNOWN, a member's or an element's of it too), or
// a const symbol's object, an element's or a member's at a constant place (tape_cc_const_value reads it).
#define BUSTER_TAPE_CONST_READ(v) \
    ((((v)->kind == TAPE_VALUE_LOCAL) & (((v)->sym & BUSTER_TAPE_LOCAL_CONST_KNOWN) != 0)) | \
     ((((v)->kind == TAPE_VALUE_GLOBAL) | (((v)->kind == TAPE_VALUE_IND) & ((v)->sym != 0) & ((v)->index == 0))) & \
      (((v)->type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == BUSTER_TAPE_TYPE_CONST)))

// Whether `v` reads a const object clang folds in an expression (#4584): a symbol's, or a local's a constant
// initializer gave (BUSTER_TAPE_LOCAL_CONST_VALUE; a run-time initialized local const folds nowhere).
#define BUSTER_TAPE_CONST_FOLDED(v) \
    (BUSTER_TAPE_CONST_READ(v) && ((v)->kind != TAPE_VALUE_LOCAL || (((v)->sym & BUSTER_TAPE_LOCAL_CONST_VALUE) != 0)))

// Whether `v` is a value made from such a read by an operator (#4584, BUSTER_TAPE_VALUE_CONST_DERIVED): a register's
// or an indirect one's, never a constant's nor an object in memory (whose own-const bit is its place's), and with no
// arm summary's bits (a conditional's result, whose top summary bit is this bit's, is none here: its arms are
// summarized instead).
#define BUSTER_TAPE_VALUE_DERIVED_KINDS BUSTER_TAPE_KINDS_GP
#define BUSTER_TAPE_CONST_DERIVED(v) \
    ((((BUSTER_TAPE_VALUE_DERIVED_KINDS >> (v)->kind) & 1u) != 0) & (((v)->flags & BUSTER_TAPE_VALUE_CONST_DERIVED) != 0) & (((v)->flags & 0x7cu) == 0))

// A const symbol's integer of class `cls` that `v` reads, as an immediate into `known` (tape_cc_const_value below).
static __attribute__((noinline, cold)) bool tape_cc_const_value(const TapeCC* cc, const TapeValue* v, uint32_t cls, TapeValue* known);

static __attribute__((noinline, cold)) const TapeConstLocal* tape_cc_const_local_find(const TapeCC* cc, const TapeValue* v);
static __attribute__((noinline, cold)) bool tape_cc_fold_known(const TapeCC* cc, const TapeValue* v, int64_t* value);

// One arm's summary (BUSTER_TAPE_VALUE_ARMS's bits): an integer or floating constant's, or a conditional's.
static __attribute__((cold, noinline)) uint32_t tape_cc_arm_summary(const TapeCC* cc, const TapeValue* v, uint32_t cls)
{
    // (A const object's read, or a value made from one (#4584): a symbol's at its read value, another's at the most
    // bits any arm may need, as a wide constant's. One step, not a recursive call: the call graph takes no cycle
    // here, and the folded value's own branches below are the recursion's.)
    TapeValue known;
    if (v->kind != TAPE_VALUE_IMM && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) && BUSTER_TAPE_CONST_READ(v) &&
        v->kind != TAPE_VALUE_LOCAL && tape_cc_const_value(cc, v, cls, &known))
    {
        v = &known;
    }
    else if (v->kind == TAPE_VALUE_REG && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && BUSTER_TAPE_CONST_DERIVED(v) && tape_cc_fold_known(cc, v, &known.imm))
    {
        // A value the path folded (#4252, tape_cc_fold_note): that value.
        known.type = v->type;
        known.kind = TAPE_VALUE_IMM;
        v = &known;
    }
    else if (v->kind == TAPE_VALUE_LOCAL && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && BUSTER_TAPE_CONST_FOLDED(v))
    {
        // A const local's arm whose initializer was a constant (#4252, its note): that constant, as clang folds it
        // (the compiler's own `flags ? local_object : ...`, a uint8_t's arm at its value, not at the most bits).
        const TapeConstLocal* const note = tape_cc_const_local_find(cc, v);
        if (note != NULL && note->state == BUSTER_TAPE_CONST_LOCAL_VALUE && note->disp == v->disp)
        {
            known = (TapeValue){ .type = v->type, .kind = TAPE_VALUE_IMM, .imm = note->value };
            v = &known;
        }
    }
    uint32_t summary = v->kind == TAPE_VALUE_IMM ? 0u : (v->flags & BUSTER_TAPE_VALUE_ARMS);
    if (v->kind != TAPE_VALUE_IMM && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) &&
             (BUSTER_TAPE_CONST_FOLDED(v) || BUSTER_TAPE_CONST_DERIVED(v)))
    {
        // (No more bits than its own type holds (#4252): a uint16_t arm, `(uint16_t)(general | 1u << 11)` of the
        // compiler's own, fits a uint16_t whatever clang folds it to. Unsigned steps 1, 4, 7 and 10 hold 8, 16, 32
        // and 64 bits; a signed type's one less, and its negative steps as many.)
        const uint32_t level = tape_class_sizes[cls] <= 1u ? 0u : (tape_class_sizes[cls] <= 2u ? 1u : (tape_class_sizes[cls] <= 4u ? 2u : 3u));
        const uint32_t is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? 1u : 0u;
        summary = tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) ? ((3u * level + 1u - is_signed) << 2) | ((is_signed * level) << 6) : (10u << 2) | (3u << 6);
    }
    else if (v->kind != TAPE_VALUE_IMM)
    {
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
    {
        bool negative = false;
        const uint32_t bits = tape_imm_bits(cc, cls, v, &negative);
        const uint32_t is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || cls == TAPE_CLASS_I128 ? 1u : 0u;
        if (negative)
        {
            const uint32_t step = bits <= 8u ? 0u : (bits <= 16u ? 1u : (bits <= 32u ? 2u : 3u));
            summary = step << 6;
        }
        else
        {
            const uint32_t step = bits <= 7u ? 0u : (bits == 8u ? 1u + is_signed : (bits < 16u ? 3u : (bits == 16u ? 4u + is_signed : (bits < 32u ? 6u : (bits == 32u ? 7u + is_signed : (bits < 64u ? 9u : 10u))))));
            summary = step << 2;
        }
    }
    else if (cls == TAPE_CLASS_F80)
    {
        summary = BUSTER_TAPE_ARMS_STEP_FLOAT << 2;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
    {
        const double d = tape_imm_double(v->imm);
        summary = d == 0.0 || d == 1.0 ? 0u : BUSTER_TAPE_ARMS_STEP_FLOAT << 2;
    }
    return summary;
}

// Two summaries as one: the most bits of each kind, a floating arm's mark kept beside the integer arms' bits.
static uint32_t tape_arms_merge(uint32_t a, uint32_t b)
{
    const uint32_t pa = BUSTER_TAPE_ARMS_POSITIVE(a);
    const uint32_t pb = BUSTER_TAPE_ARMS_POSITIVE(b);
    uint32_t positive = pa > pb ? pa : pb;
    if (positive >= BUSTER_TAPE_ARMS_STEP_FLOATING)
    {
        const uint32_t bits = tape_arms_step_bits[pa] > tape_arms_step_bits[pb] ? tape_arms_step_bits[pa] : tape_arms_step_bits[pb];
        positive = bits <= 7u ? BUSTER_TAPE_ARMS_STEP_FLOAT : (bits <= 16u ? 11u : (bits <= 32u ? 12u : 14u));
    }
    const uint32_t na = BUSTER_TAPE_ARMS_NEGATIVE(a);
    const uint32_t nb = BUSTER_TAPE_ARMS_NEGATIVE(b);
    return (positive << 2) | ((na > nb ? na : nb) << 6);
}

// Whether a bit-field of `width` bits, signed or not, holds an integer constant as clang's AnalyzeBitFieldAssignment
// decides: a source no wider than the field, or the value in the field's range, or, where unary - or ~ made it
// (`sign_bits`) and it is negative or unsigned, its significant bits no more than the field's.
static bool tape_bitfield_holds(const TapeCC* cc, uint32_t cls, const TapeValue* v, uint32_t width, bool field_signed, bool sign_bits)
{
    bool negative = false;
    const uint32_t bits = tape_imm_bits(cc, cls, v, &negative);
    const int64_t value = tape_imm_normalize(cls, v->imm);
    // (A _Bool's value is one bit wide, as clang evaluates it.)
    const uint32_t source = cls == TAPE_CLASS_BOOL ? 1u : (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128) ? 128u : tape_class_sizes[cls] * 8u);
    // The source's bits read as a signed number of its width, for the significant bits.
    const int64_t pattern = source >= 64u ? value : (int64_t)((uint64_t)value << (64u - source)) >> (64u - source);
    // (A pool's constant has more than 64: its bits, which are as many.)
    const uint32_t significant = (v->flags & BUSTER_TAPE_VALUE_WIDE_POOL) != 0 && source == 128u ? bits : 64u - (uint32_t)__builtin_clrsbll(pattern);
    const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || cls == TAPE_CLASS_I128;
    bool holds = source <= width || (sign_bits && (!is_signed || negative) && significant <= width);
    if (!holds)
    {
        // In the field's range: a negative value's signed bits, a non-negative one's bits, no more than it holds.
        holds = negative ? field_signed && bits <= width : bits + (field_signed ? 1u : 0u) <= width;
    }
    return holds;
}

// Whether an integer converts to a floating type of `significand` bits exactly.
static bool tape_imm_float_exact(const TapeCC* cc, uint32_t cls, const TapeValue* v, uint32_t significand)
{
    bool negative = false;
    (void)tape_imm_bits(cc, cls, v, &negative);
    const uint64_t value = (uint64_t)tape_imm_normalize(cls, v->imm);
    const uint64_t magnitude = negative ? 0u - value : value;
    return magnitude == 0 || 64u - (uint32_t)__builtin_clzll(magnitude) - (uint32_t)__builtin_ctzll(magnitude) <= significand;
}

// Whether `v` reads a const object whose value clang may fold in an implicit conversion's check (#4584): an initialized
// local's (BUSTER_TAPE_LOCAL_CONST_KNOWN, a member's or an element's of it too), or
// a const symbol's object, an element's or a member's at a constant place (tape_cc_const_value reads it).
#define BUSTER_TAPE_CONST_READ(v) \
    ((((v)->kind == TAPE_VALUE_LOCAL) & (((v)->sym & BUSTER_TAPE_LOCAL_CONST_KNOWN) != 0)) | \
     ((((v)->kind == TAPE_VALUE_GLOBAL) | (((v)->kind == TAPE_VALUE_IND) & ((v)->sym != 0) & ((v)->index == 0))) & \
      (((v)->type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == BUSTER_TAPE_TYPE_CONST)))

// The note of the const local `v` reads (TapeConstLocal, #4252), the newest whose bytes hold its place (a member's or an
// element's read is the local's), or NULL where none was noted or the function's overflowed.
static __attribute__((noinline, cold)) const TapeConstLocal* tape_cc_const_local_find(const TapeCC* cc, const TapeValue* v)
{
    const TapeConstLocal* found = NULL;
    const uint32_t count = cc->const_local_count <= BUSTER_TAPE_CONST_LOCALS ? cc->const_local_count : 0u;
    for (uint32_t i = count; i > 0 && found == NULL; i -= 1)
    {
        const TapeConstLocal* const note = cc->const_locals + (i - 1u);
        const bool inside = v->disp >= note->disp && (int64_t)v->disp < (int64_t)note->disp + (int64_t)note->size;
        found = inside && note->reg == v->reg ? note : NULL;
    }
    return found;
}

// A const symbol's integer of class `cls` that `v` reads, as an immediate into `known`: its defined, not weak object's
// bytes at the value's place (an object of the zero-fill section reads 0). False where the path doesn't know it.
static __attribute__((noinline, cold)) bool tape_cc_const_value(const TapeCC* cc, const TapeValue* v, uint32_t cls, TapeValue* known)
{
    bool result = false;
    const bool symbol = (v->kind == TAPE_VALUE_GLOBAL || v->kind == TAPE_VALUE_IND) && v->sym < cc->compiled->sym_count;
    if (symbol && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && cls != TAPE_CLASS_BOOL)
    {
        const TapeObjSym* const object = cc->compiled->syms + v->sym;
        const uint8_t* const bytes = cc->compiled->sections[object->section].bytes;
        const uint32_t size = tape_class_sizes[cls];
        if ((object->flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_WEAK)) == BUSTER_TAPE_SYM_DEFINED && v->disp >= 0 && (uint64_t)v->disp + size <= object->size)
        {
            uint64_t value = 0;
            if (bytes != NULL)
            {
                memcpy(&value, bytes + object->value + (uint64_t)v->disp, size);
            }
            *known = (TapeValue){ .type = v->type, .kind = TAPE_VALUE_IMM, .imm = tape_imm_normalize(cls, (int64_t)value) };
            result = true;
        }
    }
    return result;
}

// The place on the value stack of `v`, from 0, or BUSTER_TAPE_FOLD_PLACES where it isn't one of the first ones (a copy
// of a value elsewhere, or a place past them).
static inline uintptr_t tape_cc_fold_place(const TapeCC* cc, const TapeValue* v)
{
    const uintptr_t offset = (uintptr_t)v - (uintptr_t)cc->values;
    const uintptr_t place = offset / sizeof(TapeValue);
    return (uintptr_t)v >= (uintptr_t)cc->values && offset % sizeof(TapeValue) == 0 && place < BUSTER_TAPE_FOLD_PLACES ? place : BUSTER_TAPE_FOLD_PLACES;
}

// The value the path folded for `v` (#4252, tape_cc_fold_note): a register's value made from const objects' reads, at
// a place whose note has its register and type still.
static __attribute__((noinline, cold)) bool tape_cc_fold_known(const TapeCC* cc, const TapeValue* v, int64_t* value)
{
    const uintptr_t place = tape_cc_fold_place(cc, v);
    const bool known = place < BUSTER_TAPE_FOLD_PLACES && ((cc->fold_marks >> place) & 1u) != 0 && v->kind == TAPE_VALUE_REG &&
                       cc->fold_regs[place] == v->reg && cc->fold_types[place] == v->type && BUSTER_TAPE_CONST_DERIVED(v);
    *value = known ? cc->fold_values[place] : 0;
    return known;
}

// An integer operand's value where clang folds it and the path knows it (#4252): a constant's, a const local's its
// note gave, a const symbol's object's, or one the path folded (tape_cc_fold_known).
static __attribute__((noinline, cold)) bool tape_cc_fold_operand(const TapeCC* cc, const TapeValue* v, int64_t* value)
{
    TapeValue known;
    const uint32_t cls = tape_cc_class(cc, v->type);
    bool result = false;
    *value = 0;
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) || cls == TAPE_CLASS_BOOL)
    {
    }
    else if (v->kind == TAPE_VALUE_IMM)
    {
        *value = tape_imm_normalize(cls, v->imm);
        result = true;
    }
    else if (v->kind == TAPE_VALUE_LOCAL)
    {
        const TapeConstLocal* const note = BUSTER_TAPE_CONST_FOLDED(v) ? tape_cc_const_local_find(cc, v) : NULL;
        result = note != NULL && note->state == BUSTER_TAPE_CONST_LOCAL_VALUE && note->disp == v->disp;
        *value = result ? tape_imm_normalize(cls, note->value) : 0;
    }
    else if (BUSTER_TAPE_CONST_READ(v) && v->kind != TAPE_VALUE_REG && (v->kind != TAPE_VALUE_IND || v->sym != 0) && tape_cc_const_value(cc, v, cls, &known))
    {
        *value = known.imm;
        result = true;
    }
    else
    {
        result = tape_cc_fold_known(cc, v, value);
    }
    return result;
}

// A binary operator's operands clang folds (#4252): their values, where the path knows both, kept in the TapeCC
// (fold_x, fold_y, fold_both) for tape_cc_fold_note after it, so that tape_cc_binary keeps nothing of them.
static __attribute__((noinline, cold)) void tape_cc_fold_operands(TapeCC* cc, const TapeValue* a, const TapeValue* b)
{
    cc->fold_both = tape_cc_fold_operand(cc, a, &cc->fold_x) && tape_cc_fold_operand(cc, b, &cc->fold_y);
}

// After a binary operator whose operands clang folds (#4252): `a`, its result, noted at its place with the value
// `token` makes of `x` and `y` where the path knew both and `a` is a register's value made from const objects' reads,
// and the place's note dropped otherwise. The bitwise operators, +, - and * in the result's class (modular, as
// -fwrapv's and unsigned arithmetic are), and the shifts by a count inside its width; any other leaves no note.
static __attribute__((noinline, cold)) void tape_cc_fold_note(TapeCC* cc, const TapeValue* a, uint32_t token, bool known, int64_t x, int64_t y)
{
    const uintptr_t place = tape_cc_fold_place(cc, a);
    const uint32_t cls = tape_cc_class(cc, a->type);
    const uint32_t width = tape_class_sizes[cls] * 8u;
    const bool shift = token == TAPE_SHL || token == TAPE_SHR;
    bool made = known && place < BUSTER_TAPE_FOLD_PLACES && a->kind == TAPE_VALUE_REG && BUSTER_TAPE_CONST_DERIVED(a) &&
                tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && cls != TAPE_CLASS_BOOL && (!shift || (y >= 0 && y < (int64_t)width));
    uint64_t value = 0;
    switch (token)
    {
        case TAPE_PIPE: value = (uint64_t)x | (uint64_t)y; break;
        case TAPE_AMP: value = (uint64_t)x & (uint64_t)y; break;
        case TAPE_CARET: value = (uint64_t)x ^ (uint64_t)y; break;
        case TAPE_PLUS: value = (uint64_t)x + (uint64_t)y; break;
        case TAPE_MINUS: value = (uint64_t)x - (uint64_t)y; break;
        case TAPE_STAR: value = (uint64_t)x * (uint64_t)y; break;
        case TAPE_SHL: value = made ? (uint64_t)x << y : 0u; break;
        case TAPE_SHR: value = made ? (tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? (uint64_t)(x >> y) : (uint64_t)x >> y) : 0u; break;
        default: made = false; break;
    }
    if (place < BUSTER_TAPE_FOLD_PLACES)
    {
        cc->fold_marks = made ? cc->fold_marks | (UINT64_C(1) << place) : cc->fold_marks & ~(UINT64_C(1) << place);
        cc->fold_values[place] = made ? tape_imm_normalize(cls, (int64_t)value) : 0;
        cc->fold_regs[place] = a->reg;
        cc->fold_types[place] = a->type;
    }
}

// Where -Wconstant-conversion and -Wimplicit-const-int-float-conversion, clang's run-time behavior diagnostics, are
// quiet: nowhere (a static object's initializer), where the conversion isn't evaluated (tape_cc_evaluated), or where
// its statement isn't reached (a local object's initializer). The others warn wherever the code is.
#define BUSTER_TAPE_GATE_NONE 0u
#define BUSTER_TAPE_GATE_EVALUATED 1u
#define BUSTER_TAPE_GATE_REACHED 2u

static __attribute__((noinline, cold)) const char* tape_cc_bitint_conversion_reason(const TapeCC* cc, const TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type, uint32_t* family, bool* same_width);

// The check itself: the unit leaves where the full pipeline would warn of `v`'s implicit conversion to `to_type`.
static __attribute__((cold, noinline)) void tape_cc_conversion_check(TapeCC* cc, const TapeValue* v, uint32_t to_type, uint32_t shape, uint32_t gate)
{
    const uint32_t from = tape_cc_class(cc, v->type);
    uint32_t to = tape_cc_class(cc, to_type);
    // A bit pattern's same width is quiet but in a bit-field, whose checks are -Wbitfield-constant-conversion's; and so
    // is a brace's own character element's (BUSTER_TAPE_LAST_LISTED), but one a comma made, or a bit-field's. The
    // listed mark is no operation's: the checks below read the shape without it.
    const bool pattern = (shape & BUSTER_TAPE_LAST_BIT_PATTERN) != 0 && to != TAPE_CLASS_BITFIELD;
    const bool listed = (shape & (BUSTER_TAPE_LAST_LISTED | BUSTER_TAPE_LAST_COMMA)) == BUSTER_TAPE_LAST_LISTED && to != TAPE_CLASS_BITFIELD && tape_cc_character_type(to_type);
    shape &= ~BUSTER_TAPE_LAST_LISTED;
#if BUSTER_TAPE_WALL
    if (to == TAPE_CLASS_BOOL)
    {
        BUSTER_TAPE_WALL_BOOL(cc, shape);
    }
#endif
    const char* reason = NULL;
    // The reason's family where it is a warning alone (BUSTER_C_TAPE_QUIET_*, #4733), else 0 (-Wint-conversion's error).
    uint32_t family = 0;
    bool gated = false;
    bool same_width = false;
    bool warning_only = false;
    if (to == TAPE_CLASS_BITFIELD)
    {
        // A constant against the field's width; the rest, a conditional's arms too, against its declared type.
        const TapeType* const field = cc->types + (to_type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t declared = tape_cc_class(cc, field->inner);
        if (v->kind == TAPE_VALUE_IMM && declared != TAPE_CLASS_BOOL && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) &&
            !tape_bitfield_holds(cc, from, v, field->bit_width, (field->flags & BUSTER_TAPE_TYPE_SIGNED) != 0, (shape & BUSTER_TAPE_LAST_SIGN_BITS) != 0))
        {
            reason = "a constant a bit-field doesn't hold (-Wbitfield-constant-conversion)";
            family = BUSTER_C_TAPE_QUIET_BITFIELD_CONSTANT_CONVERSION;
        }
        else if (v->kind != TAPE_VALUE_IMM && declared != TAPE_CLASS_BOOL && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) &&
                 (BUSTER_TAPE_CONST_FOLDED(v) || BUSTER_TAPE_CONST_DERIVED(v)))
        {
            // A const object's read, or a value made from one, a bit-field assignment truncates (#4584): a symbol's at
            // its read value, another's where its type is wider than the field or a sign made it. Each but under -w,
            // and the rest against the declared type below.
            TapeValue known;
            bool holds = false;
            if (v->kind != TAPE_VALUE_LOCAL && (v->kind != TAPE_VALUE_IND || v->sym != 0) && tape_cc_const_value(cc, v, from, &known))
            {
                holds = tape_bitfield_holds(cc, from, &known, field->bit_width, (field->flags & BUSTER_TAPE_TYPE_SIGNED) != 0,
                                            (shape & BUSTER_TAPE_LAST_SIGN_BITS) != 0);
            }
            else
            {
                holds = tape_class_sizes[from] * 8u <= field->bit_width && (shape & BUSTER_TAPE_LAST_SIGN_BITS) == 0;
            }
            if (!holds)
            {
                reason = "a value made from a const object's read a bit-field doesn't hold (-Wbitfield-constant-conversion)";
                warning_only = true;
                gated = true;
                family = BUSTER_C_TAPE_QUIET_BITFIELD_CONSTANT_CONVERSION;
            }
        }
        to = declared;
    }
    if (reason != NULL)
    {
    }
    else if (__builtin_expect(from == TAPE_CLASS_BITINT || to == TAPE_CLASS_BITINT, 0))
    {
        // A _BitInt's own (#4252: c_tape_bitint.c). A bit-field's declared _BitInt type isn't laid out.
        reason = tape_cc_bitint_conversion_reason(cc, v, from, to, to_type, &family, &same_width);
        gated = family != 0;
        warning_only = family != 0;
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128) && v->kind != TAPE_VALUE_IMM && (v->flags & BUSTER_TAPE_VALUE_ARMS) != 0)
    {
        // A 128-bit conditional's constant arms (#4252, BUSTER_TAPE_VALUE_WIDE_ARMS): a conversion to any other class,
        // a bit-field's declared one too, may change one, and leaves; one to a 128-bit type changes none (a same-width
        // constant is a bit pattern to clang).
        reason = tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128) ? NULL : "a conditional of 128-bit arms with a constant a conversion looks at";
        family = BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION;
        gated = true;
    }
    else if (to == TAPE_CLASS_PTR && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
    {
        // An integer made a pointer: only a null pointer constant is one (-Wint-conversion). A 0 an operation made, as an
        // assignment's, an initializer's, a return's or an argument's shape says (a cast, `1 - 1`), is clang's
        // -Wnon-literal-null-conversion, which speaks only where code runs (#3820; an enumerator's isn't looked at; under
        // -w too, where a statement expression's 0, which is no null pointer constant, is clang's -Wint-conversion error).
        const bool null = v->kind == TAPE_VALUE_IMM && v->imm == 0;
        reason = null ? (shape == 0u ? NULL : "an integer 0 an operation made, made a pointer (-Wnon-literal-null-conversion)") : "an integer made a pointer without a cast (-Wint-conversion)";
        // (No family: a 0 the path folded may be no integer constant expression, `(int)(0.5 - 0.5)`, whose conversion is
        // -Wint-conversion's error, #4733.)
        gated = null;
    }
    else if (tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) && to != TAPE_CLASS_BOOL && (from == TAPE_CLASS_PTR || from == TAPE_CLASS_ARRAY || from == TAPE_CLASS_FUNCTION))
    {
        reason = "a pointer made an integer without a cast (-Wint-conversion)";
    }
    else if (to == TAPE_CLASS_BOOL && (shape & BUSTER_TAPE_LAST_CONSTANT_TRUTH) != 0)
    {
        // A shift of constants or of 0, a conditional of nonzero constants, made a _Bool: clang knows its truth
        // (-Wtautological-constant-compare, #4733).
        reason = "a truth clang knows made a _Bool: a conditional of nonzero constants, a shift of constants";
        family = BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_CONSTANT_COMPARE | BUSTER_C_TAPE_QUIET_INT_IN_BOOL_CONTEXT;
    }
    else if (to == TAPE_CLASS_BOOL && (tape_cc_address_known(cc, v) || from == TAPE_CLASS_ARRAY || from == TAPE_CLASS_FUNCTION || (shape & BUSTER_TAPE_LAST_ADDRESS) != 0) &&
             !(v->kind == TAPE_VALUE_GLOBAL && v->sym == cc->compiled->section_syms[TAPE_SECTION_STRINGS]))
    {
        reason = "an address that is always true made a _Bool (-Wpointer-bool-conversion)";
        family = BUSTER_C_TAPE_QUIET_POINTER_BOOL_CONVERSION;
    }
    else if (to == TAPE_CLASS_BOOL && (shape & BUSTER_TAPE_LAST_CONSTANT_TRUTH) != 0)
    {
        // A shift of constants, or a conditional of nonzero constants, made a _Bool by an assignment, an initializer,
        // an argument or a return: clang's -Wtautological-constant-compare, as where it is a branch's truth (#4730,
        // #4727; under -w too, wider).
        reason = "a truth clang knows made a _Bool: a shift of constants, a conditional of nonzero constants (-Wtautological-constant-compare)";
        warning_only = true;
    }
    else if (__builtin_expect(v->kind != TAPE_VALUE_IMM, 0) && BUSTER_TAPE_CONST_READ(v) && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) &&
             tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER) && to != TAPE_CLASS_BOOL && from != TAPE_CLASS_BOOL)
    {
        // A const object's read, whose value clang folds where its initializer gave one (#4584): a symbol's, read here,
        // by the constant's rule (but its same width's, which the full pipeline gives where code runs alone; an object
        // not defined yet has none to fold); a local's, which the path doesn't keep, leaves where the conversion
        // narrows. Each but under -w.
        TapeValue known;
        warning_only = true;
        family = BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION;
        if (v->kind != TAPE_VALUE_LOCAL && tape_cc_const_value(cc, v, from, &known))
        {
            bool negative = false;
            const uint32_t bits = tape_imm_bits(cc, from, &known, &negative);
            const uint32_t width = tape_class_sizes[to] * 8u;
            const bool same = bits == width && (!tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) || !tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED));
            const bool quiet = negative ? bits <= width : (bits < width || same);
            reason = quiet ? NULL : "a const object's value an implicit conversion changes (-Wconstant-conversion)";
        }
        else if (v->kind == TAPE_VALUE_LOCAL && tape_class_sizes[to] < tape_class_sizes[from])
        {
            // A scalar local's note (#4252): an initializer clang can't fold is quiet, a constant's value is checked as
            // a symbol's is; anything else leaves.
            const TapeConstLocal* const note = tape_cc_const_local_find(cc, v);
            const uint32_t state = note != NULL ? note->state : BUSTER_TAPE_CONST_LOCAL_UNKNOWN;
            reason = "a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)";
            if (state == BUSTER_TAPE_CONST_LOCAL_RUNTIME)
            {
                reason = NULL;
            }
            else if (state == BUSTER_TAPE_CONST_LOCAL_MEMBERS)
            {
                // An aggregate's member: the one at the read's place and of its bytes, or zero where none covers it;
                // a read across another's bytes, or of one whose value the path didn't read, keeps leaving.
                const int64_t at = (int64_t)v->disp - (int64_t)note->disp;
                const int64_t size = (int64_t)tape_class_sizes[from];
                bool across = false;
                int64_t member = 0;
                for (uint32_t m = note->first; m < (uint32_t)note->first + note->count; m += 1)
                {
                    const TapeConstMember* const c = cc->const_members + m;
                    const bool touches = (int64_t)c->offset < at + size && at < (int64_t)c->offset + (int64_t)c->size;
                    const bool same = (int64_t)c->offset == at && (int64_t)c->size == size;
                    member = same ? c->value : member;
                    across = across || (touches && (!same || !c->known));
                }
                known = (TapeValue){ .type = v->type, .kind = TAPE_VALUE_IMM, .imm = member };
                bool negative = false;
                const uint32_t bits = tape_imm_bits(cc, from, &known, &negative);
                const uint32_t width = tape_class_sizes[to] * 8u;
                const bool same = bits == width && (!tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) || !tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED));
                const bool quiet = negative ? bits <= width : (bits < width || same);
                reason = across ? reason : (quiet ? NULL : "a const object's value an implicit conversion changes (-Wconstant-conversion)");
            }
            else if (state == BUSTER_TAPE_CONST_LOCAL_VALUE && note->disp == v->disp)
            {
                known = (TapeValue){ .type = v->type, .kind = TAPE_VALUE_IMM, .imm = note->value };
                bool negative = false;
                const uint32_t bits = tape_imm_bits(cc, from, &known, &negative);
                const uint32_t width = tape_class_sizes[to] * 8u;
                const bool same = bits == width && (!tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) || !tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED));
                const bool quiet = negative ? bits <= width : (bits < width || same);
                reason = quiet ? NULL : "a const object's value an implicit conversion changes (-Wconstant-conversion)";
            }
        }
        gated = true;
    }
    else if (__builtin_expect(v->kind != TAPE_VALUE_IMM, 0) && BUSTER_TAPE_CONST_DERIVED(v) && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) &&
             tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER) && to != TAPE_CLASS_BOOL && from != TAPE_CLASS_BOOL)
    {
        // A value made from a const object's read by an operator (#4584): a symbol element's at its read value,
        // another's where the conversion narrows, whose value clang may fold. Each but under -w. (A conditional's
        // arms are summarized below, as a literal arm's is.)
        TapeValue known;
        warning_only = true;
        gated = true;
        family = BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION;
        if (v->kind != TAPE_VALUE_LOCAL && v->kind != TAPE_VALUE_REG && (v->kind != TAPE_VALUE_IND || v->sym != 0) && tape_cc_const_value(cc, v, from, &known))
        {
            bool negative = false;
            const uint32_t bits = tape_imm_bits(cc, from, &known, &negative);
            const uint32_t width = tape_class_sizes[to] * 8u;
            const bool same = bits == width && (!tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) || !tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED));
            const bool quiet = negative ? bits <= width : (bits < width || same);
            reason = quiet ? NULL : "a value made from a const object's read an implicit conversion changes (-Wconstant-conversion)";
        }
        else if (v->kind == TAPE_VALUE_REG && tape_cc_fold_known(cc, v, &known.imm))
        {
            // A value the path folded (#4252, tape_cc_fold_note): checked as a const object's value is.
            known.type = v->type;
            known.kind = TAPE_VALUE_IMM;
            bool negative = false;
            const uint32_t bits = tape_imm_bits(cc, from, &known, &negative);
            const uint32_t width = tape_class_sizes[to] * 8u;
            const bool same = bits == width && (!tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) || !tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED));
            const bool quiet = negative ? bits <= width : (bits < width || same);
            reason = quiet ? NULL : "a value made from a const object's read an implicit conversion changes (-Wconstant-conversion)";
        }
        else if (tape_class_sizes[to] < tape_class_sizes[from])
        {
            reason = "a value made from a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)";
        }
    }
    else if (v->kind == TAPE_VALUE_IMM && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
    {
        if (tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER) && to != TAPE_CLASS_BOOL)
        {
            bool negative = false;
            const uint32_t bits = tape_imm_bits(cc, from, v, &negative);
            const uint32_t width = tape_class_sizes[to] * 8u;
            const bool src_signed = tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED) || from == TAPE_CLASS_I128;
            // (A bit pattern as wide as the target, `char c = 0xe2`, is quiet too: BUSTER_TAPE_NUMBER_BIT_PATTERN; and any
            // constant as wide as a brace's own character element, `char t[] = { 226 }`: BUSTER_TAPE_LAST_LISTED.)
            const bool quiet = negative ? bits <= width : (bits < width || (bits == width && (!tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) || !src_signed || pattern || listed)));
            reason = quiet ? NULL : "an integer constant an implicit conversion changes (-Wconstant-conversion)";
            family = BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION;
            // A positive constant exactly as wide as its signed target is clang's plain Diag (isSameWidthConstantConversion),
            // which no unreached or unevaluated code silences (#4530); a wider one's is its runtime behavior's.
            gated = true;
            same_width = !negative && bits == width;
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT) && !tape_imm_float_exact(cc, from, v, to == TAPE_CLASS_F32 ? 24u : 53u))
        {
            reason = "an integer constant a floating type doesn't hold exactly (-Wimplicit-const-int-float-conversion)";
            family = BUSTER_C_TAPE_QUIET_IMPLICIT_CONST_INT_FLOAT_CONVERSION;
            gated = true;
        }
    }
    else if (v->kind == TAPE_VALUE_IMM && tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80)))
    {
        if (tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER))
        {
            // (A long double's value isn't read: as a NaN, it leaves.)
            const double d = from == TAPE_CLASS_F80 ? __builtin_nan("") : tape_imm_double(v->imm);
            const uint32_t width = tape_class_sizes[to] * 8u;
            const double top = to == TAPE_CLASS_BOOL ? 2.0 : (double)(UINT64_C(1) << (width - 1u)) * (tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) ? 1.0 : 2.0);
            const double bottom = tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) ? -top : 0.0;
            const bool quiet = d >= bottom && d < top && __builtin_trunc(d) == d && (shape & BUSTER_TAPE_LAST_SKIPPED_FRACTION) == 0;
            reason = quiet ? NULL : "a floating constant an implicit conversion to an integer changes (-Wliteral-conversion)";
            family = BUSTER_C_TAPE_QUIET_LITERAL_CONVERSION;
        }
    }
    else if ((v->flags & BUSTER_TAPE_VALUE_ARMS) != 0)
    {
        // A conditional's arms by their summary.
        const uint32_t positive = BUSTER_TAPE_ARMS_POSITIVE(v->flags);
        const uint32_t negative = tape_arms_negative_bits[BUSTER_TAPE_ARMS_NEGATIVE(v->flags)];
        const bool floating = positive >= BUSTER_TAPE_ARMS_STEP_FLOATING;
        if (tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER) && floating)
        {
            reason = "a conditional's floating arm an implicit conversion to an integer may change (-Wliteral-conversion)";
            family = BUSTER_C_TAPE_QUIET_LITERAL_CONVERSION;
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER) && to != TAPE_CLASS_BOOL)
        {
            const uint32_t width = tape_class_sizes[to] * 8u;
            const uint32_t most = tape_arms_step_bits[positive];
            // (clang checks each arm in the conditional's context: a brace's own character element's arms are quiet at
            // its width too, `char t[] = { x ? 226 : 0 }`.)
            const bool same = !tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) || tape_arms_step_signed[positive] == 0 || listed;
            const bool quiet = negative <= width && (most < width || (most == width && same));
            reason = quiet ? NULL : "a conditional's constant arm an implicit conversion changes (-Wconstant-conversion)";
            family = BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION;
            // (An arm as wide as the target warns wherever it is, as a constant does, #4530.)
            gated = true;
            same_width = negative <= width && most == width;
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
        {
            // Exact below the steps a float's 24 bits or a double's 53 hold whole.
            const uint32_t exact = to == TAPE_CLASS_F32 ? 16u : 32u;
            const bool quiet = tape_arms_step_bits[positive] <= exact && negative <= exact;
            reason = quiet ? NULL : "a conditional's integer arm a floating type may not hold exactly (-Wimplicit-const-int-float-conversion)";
            family = BUSTER_C_TAPE_QUIET_IMPLICIT_CONST_INT_FLOAT_CONVERSION;
            gated = true;
        }
    }
    const bool unreached = gated && (gate == BUSTER_TAPE_GATE_EVALUATED ? !tape_cc_evaluated(cc) : (gate == BUSTER_TAPE_GATE_REACHED && cc->unreachable != 0));
    if (reason != NULL && unreached && same_width)
    {
        // Where the gate would have kept it quiet, a same-width constant's warning is still said (#4530): the unit
        // leaves for it, but under -w, where clang says nothing.
        tape_cc_bail_quiet(cc, family, reason);
    }
    else if (reason != NULL && !unreached && (warning_only || family != 0))
    {
        tape_cc_bail_quiet(cc, family, reason);
    }
    else if (reason != NULL && !unreached)
    {
        tape_cc_bail(cc, reason);
    }
}

// Whether `v`, a constant conditional's arm its condition skips (of shape `shape`), is a constant some narrower signed
// target takes at exactly its width: a positive decimal one of a signed type whose bits fill 8, 16, 32 or 64. clang
// checks each arm in the conditional's context with a plain Diag there (isSameWidthConstantConversion, #4530), which the
// arm's code, not kept, can't tell the conversion of: the unit leaves, but under -w.
static __attribute__((cold, noinline)) bool tape_cc_skipped_width_arm(const TapeCC* cc, const TapeValue* v, uint32_t shape)
{
    bool result = false;
    const uint32_t cls = tape_cc_class(cc, v->type);
    if (v->kind == TAPE_VALUE_IMM && (shape & BUSTER_TAPE_LAST_BIT_PATTERN) == 0 && (tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || cls == TAPE_CLASS_I128))
    {
        bool negative = false;
        const uint32_t bits = tape_imm_bits(cc, cls, v, &negative);
        const uint32_t width = cls == TAPE_CLASS_I128 ? 128u : tape_class_sizes[cls] * 8u;
        result = !negative && bits < width && (bits == 8u || bits == 16u || bits == 32u || bits == 64u);
    }
    return result;
}

// The integer constants each target class holds quietly whatever the constant's type: a range that IntRange's rule
// keeps (an unsigned target takes a negative value its width's signed bits hold), a floating type's exact integers, every
// value for the targets the check doesn't read (a pointer's null conversions aren't checked here), and none for a
// bit-field, whose width the check reads. TAPE_CLASS_VOID is a conditional's arm: the small ones, which need no summary.
static const int64_t tape_conversion_low[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_VOID] = -128, [TAPE_CLASS_I8] = -128, [TAPE_CLASS_U8] = -128, [TAPE_CLASS_I16] = -32768, [TAPE_CLASS_U16] = -32768,
    [TAPE_CLASS_I32] = INT32_MIN, [TAPE_CLASS_U32] = INT32_MIN, [TAPE_CLASS_I64] = INT64_MIN, [TAPE_CLASS_U64] = INT64_MIN, [TAPE_CLASS_PTR] = INT64_MIN,
    [TAPE_CLASS_BOOL] = INT64_MIN, [TAPE_CLASS_F32] = -(INT64_C(1) << 24), [TAPE_CLASS_F64] = -(INT64_C(1) << 53), [TAPE_CLASS_F80] = INT64_MIN,
    [TAPE_CLASS_RECORD] = INT64_MIN, [TAPE_CLASS_ARRAY] = INT64_MIN, [TAPE_CLASS_FUNCTION] = INT64_MIN, [TAPE_CLASS_BITFIELD] = 1,
    [TAPE_CLASS_UNSUPPORTED] = INT64_MIN, [TAPE_CLASS_I128] = INT64_MIN, [TAPE_CLASS_U128] = INT64_MIN,
    [TAPE_CLASS_CF32] = INT64_MIN, [TAPE_CLASS_CF64] = INT64_MIN, [TAPE_CLASS_CF80] = INT64_MIN,
};
static const int64_t tape_conversion_high[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_VOID] = 127, [TAPE_CLASS_I8] = 127, [TAPE_CLASS_U8] = 255, [TAPE_CLASS_I16] = 32767, [TAPE_CLASS_U16] = 65535,
    [TAPE_CLASS_I32] = INT32_MAX, [TAPE_CLASS_U32] = UINT32_MAX, [TAPE_CLASS_I64] = INT64_MAX, [TAPE_CLASS_U64] = INT64_MAX, [TAPE_CLASS_PTR] = INT64_MAX,
    [TAPE_CLASS_BOOL] = INT64_MAX, [TAPE_CLASS_F32] = INT64_C(1) << 24, [TAPE_CLASS_F64] = INT64_C(1) << 53, [TAPE_CLASS_F80] = INT64_MAX,
    [TAPE_CLASS_RECORD] = INT64_MAX, [TAPE_CLASS_ARRAY] = INT64_MAX, [TAPE_CLASS_FUNCTION] = INT64_MAX, [TAPE_CLASS_BITFIELD] = 0,
    [TAPE_CLASS_UNSUPPORTED] = INT64_MAX, [TAPE_CLASS_I128] = INT64_MAX, [TAPE_CLASS_U128] = INT64_MAX,
    [TAPE_CLASS_CF32] = INT64_MAX, [TAPE_CLASS_CF64] = INT64_MAX, [TAPE_CLASS_CF80] = INT64_MAX,
};
// The constants' classes whose 64 bits aren't their value: a floating one's, a 128-bit one's extension, an unsigned
// long's past INT64_MAX, and a _BitInt's (its width isn't its class's: tape_cc_bitint_conversion_reason reads it).
#define BUSTER_TAPE_CLASSES_UNREAD (BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U64) | \
                                    BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT))

// The classes a conversion from each class can be questioned at (tape_cc_conversion_check): a narrower integer, a floating
// type an integer may not be exact in, an integer from a floating value, a _Bool from an address or a floating value,
// a bit-field from anything, a pointer from an integer or the reverse (-Wint-conversion), and a _Bool from an integer
// whose truth clang knows by its shape (BUSTER_TAPE_LAST_CONSTANT_TRUTH, #4730; a shift of constants, a conditional
// of nonzero constants, #4733). A conversion to the same
// class, to a wider integer, or between integers of one width never is: each site tests its pair's bit before
// BUSTER_TAPE_CONVERSION_SUSPECT, one load and a shift (#3820).
#define BUSTER_TAPE_TARGETS(...) (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITFIELD) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT) | __VA_ARGS__)
#define BUSTER_TAPE_TARGETS_8 (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U8))
#define BUSTER_TAPE_TARGETS_16 (BUSTER_TAPE_TARGETS_8 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I16) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U16))
#define BUSTER_TAPE_TARGETS_32 (BUSTER_TAPE_TARGETS_16 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U32))
#define BUSTER_TAPE_TARGETS_64 (BUSTER_TAPE_TARGETS_32 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U64))
static const uint32_t tape_conversion_targets[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_I8] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_U8] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_I16] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_8 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_U16] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_8 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_I32] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_16 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_U32] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_16 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_I64] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_32 | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_U64] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_32 | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_PTR] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASSES_WIDE128),
    [TAPE_CLASS_BOOL] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR)),
    [TAPE_CLASS_F32] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_F64] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_F80] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL)),
    [TAPE_CLASS_ARRAY] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASSES_WIDE128),
    [TAPE_CLASS_FUNCTION] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASSES_WIDE128),
    [TAPE_CLASS_BITFIELD] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64),
    [TAPE_CLASS_I128] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR)),
    [TAPE_CLASS_U128] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR)),
    [TAPE_CLASS_BITINT] = BUSTER_TAPE_TARGETS(BUSTER_TAPE_TARGETS_64 | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASSES_WIDE128),
};
#define BUSTER_TAPE_CONVERSION_TARGET(from, to) (((tape_conversion_targets[(from)] >> (to)) & 1u) != 0)

// Whether an implicit conversion's value has a type other than its target's, the test before every check of one: a
// value of the target's own type needs none (#3820). Its class is the target's, and the table above questions no
// conversion to the same class but a bit-field's, whose value of the field's own type is the one an assignment to it
// left, which the field holds. The types match at about three of four assignments and arguments in sqlite3.c.
#define BUSTER_TAPE_TYPES_DIFFER(from, to) __builtin_expect((from) != (to), 0)

// Whether `v`'s implicit conversion from class `from` to class `to` needs tape_cc_conversion_check: a constant out of
// the range the target holds whatever its type (or whose bits the range can't read), or a conditional with constant
// arms; in the -Wall variant, a << made _Bool (#4731; BUSTER_TAPE_LAST_WALL_SHIFT is 0 in the other units).
#define BUSTER_TAPE_CONVERSION_SUSPECT(v, from, to, shape) \
    ((((v)->kind == TAPE_VALUE_IMM) & (((v)->imm < tape_conversion_low[(to)]) | ((v)->imm > tape_conversion_high[(to)]) | (((BUSTER_TAPE_CLASSES_UNREAD >> (from)) & 1u) != 0))) | \
     BUSTER_TAPE_CONST_READ(v) | \
     (tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) & BUSTER_TAPE_CONST_DERIVED(v)) | \
     (((v)->kind != TAPE_VALUE_IMM) & (((v)->flags & BUSTER_TAPE_VALUE_ARMS) != 0)) | \
     (((((BUSTER_TAPE_KINDS_ADDRESS >> (v)->kind) & 1u) != 0) | ((from) == TAPE_CLASS_ARRAY) | ((from) == TAPE_CLASS_FUNCTION) | \
       (((shape) & (BUSTER_TAPE_LAST_ADDRESS | BUSTER_TAPE_LAST_CONSTANT_TRUTH)) != 0)) & ((to) == TAPE_CLASS_BOOL)) | \
     (((to) == TAPE_CLASS_PTR) & !(((v)->kind == TAPE_VALUE_IMM) & ((v)->imm == 0) & ((shape) == 0u))) | \
     (((((BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) >> (to)) & 1u) != 0) & ((to) != TAPE_CLASS_BOOL) & (((from) == TAPE_CLASS_PTR) | ((from) == TAPE_CLASS_ARRAY) | ((from) == TAPE_CLASS_FUNCTION))) | \
     ((((shape) & BUSTER_TAPE_LAST_WALL_SHIFT) != 0) & ((to) == TAPE_CLASS_BOOL)))

static inline bool tape_cc_record_copy_compatible(const TapeCC* cc, uint32_t a, uint32_t b)
{
    const uint32_t x = a >> BUSTER_TAPE_TYPE_SHIFT;
    const uint32_t y = b >> BUSTER_TAPE_TYPE_SHIFT;
    bool compatible = x == y;
    if (!compatible)
    {
        const TapeType* const tx = cc->types + x;
        const TapeType* const ty = cc->types + y;
        // Vector values also use the record class. Keep their existing same-size conversions (not between an
        // ext_vector_type's and vector_size's, #4252).
        compatible = tx->size == ty->size && tx->kind == ty->kind &&
                     (tx->kind == TAPE_TYPE_VECTOR ? ((tx->flags ^ ty->flags) & BUSTER_TAPE_TYPE_EXT_VECTOR) == 0 : tape_record_origin(tx, x) == tape_record_origin(ty, y));
    }
    return compatible;
}

// Two function types of which one (at least) has no prototype, with compatible results (C11 6.7.6.3p15, #4343): the
// prototype isn't variadic and each of its parameters' types is its own default promotion (not _Bool, a char, a short
// or a float), and the one without a prototype has no parameters (a definition's would be compared promoted: wider).
static __attribute__((noinline, cold)) bool tape_cc_unprototyped_compatible(const TapeCC* cc, const TapeType* ta, const TapeType* tb)
{
    const bool a_old = (ta->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0;
    const bool b_old = (tb->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0;
    const TapeType* const unprototyped = a_old ? ta : tb;
    const TapeType* const prototyped = a_old ? tb : ta;
    bool compatible = (a_old && b_old) || (unprototyped->count == 0 && (prototyped->flags & BUSTER_TAPE_TYPE_VARIADIC) == 0);
    const uint32_t unpromoted = BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I16) |
                                BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U16) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_UNSUPPORTED);
    for (uint32_t i = 0; i < prototyped->count && compatible && !(a_old && b_old); i += 1)
    {
        compatible = (BUSTER_TAPE_CLASS_BIT(tape_cc_class(cc, cc->params[prototyped->first + i])) & unpromoted) == 0;
    }
    return compatible;
}

// Whether two pointers have compatible pointees apart from their immediate qualifiers. Qualifiers farther in are
// part of the type, and comparing an array discards its elements' qualifiers at the immediate level.
static bool tape_cc_pointees_compatible(const TapeCC* cc, uint32_t a, uint32_t b)
{
    bool compatible = false;
    bool comparing = true;
    uint32_t x = tape_cc_pointee(cc, a);
    uint32_t y = tape_cc_pointee(cc, b);
    for (uint32_t steps = 0; comparing && steps < 8u; steps += 1)
    {
        x = tape_cc_unqualified(x);
        y = tape_cc_unqualified(y);
        comparing = false;
        if (x == y)
        {
            compatible = true;
        }
        else if (tape_cc_is_pointer(x) && tape_cc_is_pointer(y))
        {
            compatible = tape_cc_types_compatible(cc, x, y);
            if (!compatible && (x & BUSTER_TAPE_TYPE_DECORATION) == (y & BUSTER_TAPE_TYPE_DECORATION))
            {
                const TapeType* const tx = cc->types + (x >> BUSTER_TAPE_TYPE_SHIFT);
                compatible = (tx->kind == TAPE_TYPE_STRUCT || tx->kind == TAPE_TYPE_UNION) && tape_cc_record_copy_compatible(cc, x, y);
            }
        }
        else if (!tape_cc_is_pointer(x) && !tape_cc_is_pointer(y))
        {
            const TapeType* const tx = cc->types + (x >> BUSTER_TAPE_TYPE_SHIFT);
            const TapeType* const ty = cc->types + (y >> BUSTER_TAPE_TYPE_SHIFT);
            if (tx->kind == TAPE_TYPE_ARRAY && ty->kind == TAPE_TYPE_ARRAY &&
                (tx->count == ty->count || ((tx->flags | ty->flags) & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 || ((tx->marks | ty->marks) & BUSTER_TAPE_MARK_VARIABLE) != 0))
            {
                x = tx->inner;
                y = ty->inner;
                comparing = true;
            }
            else if (tx->kind == TAPE_TYPE_FUNCTION && ty->kind == TAPE_TYPE_FUNCTION)
            {
                compatible = tape_cc_types_compatible(cc, x, y);
            }
            else if ((tx->kind == TAPE_TYPE_VECTOR && ty->kind == TAPE_TYPE_VECTOR) || (tx->kind == TAPE_TYPE_BASIC && ty->kind == TAPE_TYPE_BASIC))
            {
                // (One type under two typedefs' handles, and an enum and its integer type: tape_cc_types_compatible
                // says which vectors and which integers are.)
                compatible = tape_cc_types_compatible(cc, x, y);
            }
            else if ((tx->kind == TAPE_TYPE_STRUCT || tx->kind == TAPE_TYPE_UNION) && tx->kind == ty->kind)
            {
                compatible = tape_cc_record_copy_compatible(cc, x, y);
            }
        }
    }
    if (!compatible && (a & BUSTER_TAPE_TYPE_DEPTH) == 1u && (b & BUSTER_TAPE_TYPE_DEPTH) == 1u)
    {
        const TapeType* const ta = cc->types + (a >> BUSTER_TAPE_TYPE_SHIFT);
        const TapeType* const tb = cc->types + (b >> BUSTER_TAPE_TYPE_SHIFT);
        compatible = ta->kind == TAPE_TYPE_FUNCTION && tb->kind == TAPE_TYPE_FUNCTION && ((ta->flags | tb->flags) & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 &&
                     tape_cc_types_compatible(cc, tape_cc_unqualified(ta->inner), tape_cc_unqualified(tb->inner)) && tape_cc_unprototyped_compatible(cc, ta, tb);
    }
    return compatible;
}

// An array's qualifiers can be on its handle or on its innermost element.
static uint32_t tape_cc_array_qualifiers(const TapeCC* cc, uint32_t type)
{
    uint32_t qualifiers = tape_cc_own_qualifiers(type);
    for (uint32_t steps = 0; steps < 8u && tape_cc_class(cc, type) == TAPE_CLASS_ARRAY; steps += 1)
    {
        type = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
        qualifiers |= tape_cc_own_qualifiers(type);
    }
    return qualifiers;
}

static bool tape_cc_const_base(const TapeCC* cc, uint32_t type)
{
    return (tape_cc_array_qualifiers(cc, type) & BUSTER_TAPE_QUALIFIER_CONST) != 0;
}

// Whether a conversion of a value of type `from` (class `cls`) to type `to` needs tape_cc_qualifier_check: the types
// differ, the target is a pointer, and the source is a pointer, array or function. Common safe conversions are
// adding qualifiers to a single pointer's target or converting through unqualified void*.
#define BUSTER_TAPE_VOID_POINTER (BUSTER_TAPE_T_VOID + 1u)
// Whether a value of type `from` made an object of an enum's type `to` may be another enum's (#3820): only types that
// differ, a test POINTERS_DIFFER already makes; then the enum's handle (an `else` of POINTERS_DIFFER's, whose `to` is a
// pointer's). The value's enum is looked at in tape_cc_enum_conversion, a bit-field's too.
#define BUSTER_TAPE_ENUMS_DIFFER(from, to) (__builtin_expect((from) != (to), 0) && __builtin_expect((to) >= BUSTER_TAPE_ENUM_HANDLE, 0))

#define BUSTER_TAPE_POINTERS_DIFFER(from, to, cls) \
    (__builtin_expect((from) != (to), 0) && ((to) & BUSTER_TAPE_TYPE_DEPTH) != 0 && \
     !((((from) ^ (to)) & ~BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == 0 && ((from) & (to)) == (from) && ((to) & BUSTER_TAPE_TYPE_DEPTH) == 1u) && \
     (((from) & BUSTER_TAPE_TYPE_DEPTH) != 0 || (cls) == TAPE_CLASS_ARRAY || (cls) == TAPE_CLASS_FUNCTION) && \
     !((((to) == BUSTER_TAPE_VOID_POINTER) && ((from) & BUSTER_TAPE_TYPE_QUALIFIERS) == 0 && ((from) & BUSTER_TAPE_TYPE_DEPTH) != 0) || \
       (from) == BUSTER_TAPE_VOID_POINTER))

static inline bool tape_cc_void_pointer(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) == 1u && tape_cc_unqualified(tape_cc_pointee(cc, type)) == BUSTER_TAPE_T_VOID;
}

static __attribute__((noinline, cold)) uint32_t tape_cc_pointer_join(TapeCC* cc, uint32_t a, uint32_t b)
{
    uint32_t type = tape_cc_unqualified(a);
    if (a != b)
    {
        const uint32_t x = tape_cc_pointee(cc, a);
        const uint32_t y = tape_cc_pointee(cc, b);
        const bool to_void = tape_cc_void_pointer(cc, a) || tape_cc_void_pointer(cc, b);
        const uint32_t qualifiers = tape_cc_array_qualifiers(cc, x) | tape_cc_array_qualifiers(cc, y);
        // (A void pointer joins an object's pointer alone: beside a function's it is clang's mismatch too, #4730.)
        const bool function = tape_cc_class(cc, x) == TAPE_CLASS_FUNCTION || tape_cc_class(cc, y) == TAPE_CLASS_FUNCTION;
        if ((!to_void || function) && !tape_cc_pointees_compatible(cc, a, b))
        {
            tape_cc_bail_warning(cc, "a conditional between pointers to distinct types (-Wpointer-type-mismatch)");
            type = tape_cc_pointer_to(cc, tape_cc_qualify(cc, BUSTER_TAPE_T_VOID, qualifiers));
        }
        else
        {
            type = tape_cc_pointer_to(cc, tape_cc_qualify(cc, to_void ? BUSTER_TAPE_T_VOID : x, qualifiers));
        }
    }
    return type;
}

// An implicit conversion may add qualifiers at the pointee's own level. It may not drop them or change a nested
// pointee's type.
static __attribute__((noinline, cold)) void tape_cc_qualifier_check(TapeCC* cc, const TapeValue* v, uint32_t to_type)
{
    uint32_t from_type = v->type;
    if ((from_type & BUSTER_TAPE_TYPE_DEPTH) == 0 && tape_cc_class(cc, from_type) == TAPE_CLASS_ARRAY)
    {
        const uint32_t inner = cc->types[from_type >> BUSTER_TAPE_TYPE_SHIFT].inner;
        from_type = tape_cc_pointer_to(cc, tape_cc_qualify(cc, inner, tape_cc_own_qualifiers(from_type)));
    }
    else if ((from_type & BUSTER_TAPE_TYPE_DEPTH) == 0 && tape_cc_class(cc, from_type) == TAPE_CLASS_FUNCTION)
    {
        from_type = tape_cc_pointer_to(cc, from_type);
    }
    bool transparent = false;
    uint32_t member_qualifiers = 0;
    for (uint32_t i = 0; i < cc->transparent_count; i += 1)
    {
        // (A transparent union's parameter, which the first member's type names, takes any member's type: a pointer to
        // a qualified type only where a member points to one, or clang's error.)
        const bool union_type = tape_cc_unqualified(cc->transparent_types[i]) == tape_cc_unqualified(to_type);
        const TapeType* const record = cc->types + (cc->transparent_unions[i] >> BUSTER_TAPE_TYPE_SHIFT);
        for (uint32_t m = 0; union_type && m < record->count; m += 1)
        {
            const uint32_t member = cc->members[record->first + m].type;
            member_qualifiers |= tape_cc_is_pointer(member) ? tape_cc_array_qualifiers(cc, tape_cc_pointee(cc, member)) : 0u;
        }
        transparent = transparent || union_type;
    }
    if (transparent && tape_cc_is_pointer(from_type) && (tape_cc_array_qualifiers(cc, tape_cc_pointee(cc, from_type)) & ~member_qualifiers) != 0)
    {
        tape_cc_bail(cc, "a pointer's conversion that drops its pointee's qualifiers (-Wincompatible-pointer-types-discards-qualifiers)");
    }
    else if (tape_cc_is_pointer(from_type) && tape_cc_is_pointer(to_type) && !transparent)
    {
        const uint32_t from = tape_cc_array_qualifiers(cc, tape_cc_pointee(cc, from_type));
        const uint32_t to = tape_cc_array_qualifiers(cc, tape_cc_pointee(cc, to_type));
        if (!tape_cc_void_pointer(cc, from_type) && !tape_cc_void_pointer(cc, to_type) && !tape_cc_pointees_compatible(cc, from_type, to_type))
        {
            const uint32_t difference = (from_type ^ to_type) & BUSTER_TAPE_TYPE_QUALIFIERS;
            tape_cc_bail(cc, difference != 0 && (from_type & ~BUSTER_TAPE_TYPE_QUALIFIERS) == (to_type & ~BUSTER_TAPE_TYPE_QUALIFIERS) ?
                              "a pointer's conversion with different nested qualifiers (-Wincompatible-pointer-types-discards-qualifiers)" :
                              "a pointer's conversion between types that aren't compatible (-Wincompatible-pointer-types, -Wpointer-sign)");
        }
        else if ((from & ~to) != 0)
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_DISCARDED_QUALIFIERS, "a pointer's conversion that drops its pointee's qualifiers (-Wincompatible-pointer-types-discards-qualifiers)");
        }
        else if (__builtin_expect((from_type & BUSTER_TAPE_TYPE_DEPTH) == 1u && (to_type & BUSTER_TAPE_TYPE_DEPTH) == 1u, 1) &&
                 (cc->types[to_type >> BUSTER_TAPE_TYPE_SHIFT].marks & ~cc->types[from_type >> BUSTER_TAPE_TYPE_SHIFT].marks & BUSTER_TAPE_MARK_NORETURN) != 0 &&
                 cc->types[from_type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_FUNCTION &&
                 !(((BUSTER_TAPE_KINDS_SYMBOL | BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_GLOBAL_GOT)) >> v->kind & 1u) != 0 && (cc->compiled->sym_calls[v->sym] & BUSTER_TAPE_CALL_NORETURN) != 0))
        {
            // A pointer to a function that returns made a pointer to a noreturn one: clang's error (#4720); the other
            // way is quiet, and so is a function declared noreturn, whose type clang marks.
            tape_cc_bail(cc, "a function pointer's conversion to a pointer to a noreturn function (-Wincompatible-function-pointer-types)");
        }
    }
}

// Long double (c_tape_f80.c) and floating _Complex (c_tape_complex.c), included at this file's end.
static void tape_cc_convert_f80(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type);
static void tape_cc_binary_f80(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb);
static void tape_cc_f80_push(TapeCC* cc, TapeValue* v, uint32_t cls);
static void tape_cc_f80_to_flags(TapeCC* cc, TapeValue* v, uint32_t cls);
static void tape_cc_f80_negate(TapeCC* cc, TapeValue* v);
static inline uint32_t tape_complex_common_class(uint32_t a, uint32_t b);
static void tape_cc_complex_to_flags(TapeCC* cc, TapeValue* v, uint32_t cls);
static void tape_cc_convert_complex(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type);
static void tape_cc_complex_store(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t to, uint32_t from);
static void tape_cc_complex_unary(TapeCC* cc, uint32_t token, TapeValue* v, uint32_t cls);
static void tape_cc_complex_binary(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb);
static void tape_cc_complex_return(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t result_class, uint32_t result_type);
static void tape_cc_complex_param(TapeCC* cc, uint32_t cls, uint32_t* xmm_io, uint32_t* stack_io, int32_t* disp_out);
static void tape_cc_complex_call_result(TapeCC* cc, TapeValue* callee, uint32_t result_class, uint32_t result_type);

// Whether a floating constant is true: it isn't zero. A double's by its value; a long double's by its bits, a zero's
// being all zero but the sign. (Where the program's environment is the one, tape_cc_fp_runtime, the path leaves: the
// test is the program's, which a subnormal under DAZ fails; in __builtin_constant_p's argument there, TapeCC.fp_query,
// clang's evaluator folds it, HandleConversionToBool.)
static __attribute__((noinline, cold)) bool tape_cc_imm_truth_floating(TapeCC* cc, const TapeValue* v, uint32_t cls)
{
    if (tape_cc_fp_runtime(cc))
    {
        if (cc->fp_query == 0)
        {
            tape_cc_bail(cc, "a floating constant's truth under FENV_ACCESS or strict exceptions");
        }
        cc->fp_folded = 1;
    }
    // A float's or a double's constant other than 0 or 1 made a truth (a logical operator's operand, `!`'s, a
    // condition): clang's -Wliteral-conversion, "changes value from 1.5 to true" (#4727).
    if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT) && tape_imm_double(v->imm) != 0.0 && tape_imm_double(v->imm) != 1.0)
    {
        tape_cc_bail_warning(cc, "a floating constant other than 0 or 1 made a truth (-Wliteral-conversion)");
    }
    const TapeF80* const wide = cc->f80_values + ((uint64_t)v->imm < cc->f80_count ? (uint64_t)v->imm : 0u);
    uint64_t halves[2];
    memcpy(halves, wide, 16);
    // (A __float128's: any bit but its sign's, #4246.)
    return cls == TAPE_CLASS_F80 ? (wide->significand | (wide->exponent & 0x7fffu)) != 0
                                 : (cls == TAPE_CLASS_F128 ? (halves[0] | (halves[1] & INT64_MAX)) != 0 : tape_imm_double(v->imm) != 0.0);
}

// Whether the constant `v` of the arithmetic or pointer class `cls` is true. (The floating ones out of line: this is
// inlined into the expression loop, whose registers a rare case's code would cost.)
static inline bool tape_cc_imm_truth(TapeCC* cc, const TapeValue* v, uint32_t cls)
{
    return __builtin_expect(tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128)), 0) ? tape_cc_imm_truth_floating(cc, v, cls) : v->imm != 0;
}

// A spilled indirect value's pointer back in a register.
static __attribute__((noinline)) void tape_cc_reload(TapeCC* cc, TapeValue* v)
{
    const uint32_t reg = tape_cc_gp_alloc(cc);
    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, TAPE_RBP, (int32_t)v->sym);
    v->kind = TAPE_VALUE_IND;
    v->reg = (uint8_t)reg;
    v->index = 0;
}

// A memory operand ready for an instruction.
static inline void tape_cc_ready(TapeCC* cc, TapeValue* v)
{
    if (__builtin_expect(v->kind == TAPE_VALUE_IND_SLOT, 0))
    {
        tape_cc_reload(cc, v);
    }
}

// The register a value in memory through a register can be loaded into: its own base, which the load frees.
static inline uint32_t tape_cc_reuse_or_alloc(TapeCC* cc, TapeValue* v)
{
    uint32_t reg;
    if (v->kind == TAPE_VALUE_IND && v->reg != TAPE_RBP)
    {
        reg = v->reg;
    }
    else
    {
        reg = tape_cc_gp_alloc(cc);
    }
    return reg;
}

static inline void tape_cc_free_index(TapeCC* cc, const TapeValue* v, uint32_t kept)
{
    if (v->kind == TAPE_VALUE_IND)
    {
        if (v->index != 0 && (v->index & 15u) != kept)
        {
            cc->gp_free |= 1u << (v->index & 15u);
        }
        if (v->reg != kept && v->reg != TAPE_RBP)
        {
            cc->gp_free |= 1u << v->reg;
        }
    }
}

// The extension a dirty register value of a narrow class is owed.
static void tape_cc_clean(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    if ((v->flags & BUSTER_TAPE_VALUE_DIRTY) != 0)
    {
        const uint32_t reg = v->reg;
        switch (cls)
        {
            case TAPE_CLASS_I8: tape_x_rr(cc, 0xbe | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, reg, reg); break;
            case TAPE_CLASS_U8:
            case TAPE_CLASS_BOOL: tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, reg, reg); break;
            case TAPE_CLASS_I16: tape_x_rr(cc, 0xbf | BUSTER_TAPE_X_0F, reg, reg); break;
            case TAPE_CLASS_U16: tape_x_rr(cc, 0xb7 | BUSTER_TAPE_X_0F, reg, reg); break;
            case TAPE_CLASS_I32:
            case TAPE_CLASS_U32: tape_x_rr(cc, 0x8b, reg, reg); break;
            default: break;
        }
        v->flags &= (uint8_t)~BUSTER_TAPE_VALUE_DIRTY;
    }
}

static void tape_cc_bitfield_load(TapeCC* cc, TapeValue* v);

static void tape_cc_f80_pop_temp(TapeCC* cc, TapeValue* v);
static void tape_cc_to_reg(TapeCC* cc, TapeValue* v, uint32_t cls);
static void tape_cc_to_xmm(TapeCC* cc, TapeValue* v, uint32_t cls);

// A volatile object's value where code is kept (#4196; not in sizeof's operand, a constant expression or an arm a
// constant condition skips): read here, once, at the object's own width, so that what takes the value after reads no
// narrower part of it (a cast's, a compare's byte), and a value no one uses was read all the same. A scalar's is a
// register's; a long double's and a 128-bit integer's a temporary of the frame, which their operations read as they do
// any object. The value's type is the object's unqualified, as C's lvalue conversion gives it. A record's is left as it
// was: what takes it copies it, as it copies any record (no one access reads a record), and one discarded leaves the
// path (tape_cc_discard_volatile).
static __attribute__((noinline, cold)) void tape_cc_volatile_load(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    const bool read = tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH);
    const uint32_t type = read ? tape_cc_unqualified(v->type) : v->type;
    const uint8_t flags = read ? 0 : v->flags;
    if (tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
    {
        tape_cc_to_reg(cc, v, cls);
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
    {
        tape_cc_to_xmm(cc, v, cls);
    }
    else if (cls == TAPE_CLASS_F80)
    {
        // fldt, as tape_cc_f80_push loads an object: not that function, whose conversions reach tape_cc_discard,
        // which comes here (the call graph has no cycle).
        tape_cc_ready(cc, v);
        tape_x_rm(cc, 0xdb, 5, v, 0);
        tape_cc_release(cc, v);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        tape_cc_f80_pop_temp(cc, v);
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128) || cls == TAPE_CLASS_F128)
    {
        // Its two halves, each read once (the high one first: the low one's register may be the address's own; a
        // __float128's too, #4246).
        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
        tape_cc_ready(cc, v);
        TapeValue high = *v;
        high.disp += 8;
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, &high, 0);
        const uint32_t reg = tape_cc_reuse_or_alloc(cc, v);
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, reg, v, 0);
        tape_cc_free_index(cc, v, reg);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_RBP, slot);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot + 8);
        cc->gp_free |= 1u << reg;
        *v = (TapeValue){ .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX))
    {
        // Both components read directly without calling tape_cc_f80_push (keeps the call graph acyclic).
        const uint32_t size = tape_class_sizes[cls];
        const uint32_t half = size >> 1;
        const int32_t slot = tape_cc_temp_slot(cc, size, half);
        tape_cc_ready(cc, v);
        TapeValue im = *v;
        im.disp += (int32_t)half;
        if (cls == TAPE_CLASS_CF80)
        {
            tape_x_rm(cc, 0xdb, 5, v, 0);
            tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot);
            tape_x_rm(cc, 0xdb, 5, &im, 0);
            tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot + 16);
        }
        else
        {
            const uint32_t real_cls = cls == TAPE_CLASS_CF32 ? TAPE_CLASS_F32 : TAPE_CLASS_F64;
            const uint32_t x = tape_cc_xmm_alloc(cc);
            tape_x_rm(cc, tape_x_load_ops[real_cls], x, v, 0);
            tape_x_rb(cc, tape_x_store_ops[real_cls], x, TAPE_RBP, slot);
            tape_x_rm(cc, tape_x_load_ops[real_cls], x, &im, 0);
            tape_x_rb(cc, tape_x_store_ops[real_cls], x, TAPE_RBP, slot + (int32_t)half);
            cc->xmm_free |= 1u << x;
        }
        tape_cc_release(cc, v);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        *v = (TapeValue){ .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    v->type = type;
    v->flags = flags;
}

static void tape_cc_hint_effect(TapeCC* cc);

// A volatile object's value: read where code is kept (tape_cc_volatile_load). Code that isn't kept reads nothing, and
// says so (TapeCC.unseen, for __builtin_constant_p's answer, #4122). In a hint's operand, whose code isn't kept
// (#4207), the read is an effect, as an assignment is there, and clang's -Wassume: __builtin_expect's second argument,
// which clang reads where it can't fold the first, leaves too (tape_cc_hint_effect). Not in sizeof's operand.
static __attribute__((noinline, cold)) void tape_cc_volatile_read(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    if (cc->dead == 0)
    {
        tape_cc_volatile_load(cc, v, cls);
    }
    else
    {
        cc->unseen = 1;
        if ((cc->hinted != 0) & (cc->unevaluated == 0))
        {
            tape_cc_hint_effect(cc);
        }
    }
}

// Arrays become pointers to their first element, functions pointers to themselves, bit-fields their values, a volatile
// object its value. The value's class after it.
// A function's designator whose address is taken, by its decay or by `&` (#4344): a deprecated or unavailable
// function's is clang's -Wdeprecated-declarations, or its error, as its call is (tape_cc_format_check).
// Whether the symbol `sym` is a function of clang's preserve_most convention (#4252, its placed record's).
static __attribute__((noinline, cold)) bool tape_cc_preserve_most_of(const TapeCC* cc, uint32_t sym)
{
    bool preserve_most = false;
    for (uint32_t i = 0; i < cc->placed_count; i += 1)
    {
        preserve_most |= cc->placed[i].sym == sym && cc->placed[i].preserve_most != 0;
    }
    return preserve_most;
}

// A function designator's address (a decay or `&`): one of a deprecated or unavailable function is
// -Wdeprecated-declarations', and a preserve_most function's (#4252) leaves: its convention is its type's to clang,
// which the path's pointer to it doesn't keep, so a pointer's conversion or call could take what clang refuses. Its
// direct calls are the convention's own: System V's arguments, and a caller that keeps no register across a call.
static __attribute__((noinline, cold)) void tape_cc_function_address_rare(TapeCC* cc, const TapeValue* v)
{
    if ((cc->compiled->sym_calls[v->sym] & BUSTER_TAPE_CALL_DEPRECATED) != 0)
    {
        tape_cc_bail(cc, "the address of a deprecated or unavailable function (-Wdeprecated-declarations)");
    }
    if (cc->placed_count != 0 && tape_cc_preserve_most_of(cc, v->sym))
    {
        tape_cc_bail(cc, "the address of a preserve_most function (#4252)");
    }
}

// (One test of a global's: the rare cases are a call's own, tape_cc_function_address_rare.)
static __attribute__((noinline, cold)) void tape_cc_function_address(TapeCC* cc, const TapeValue* v)
{
    const bool global = v->kind == TAPE_VALUE_GLOBAL || v->kind == TAPE_VALUE_GLOBAL_GOT;
    if (global && ((cc->compiled->sym_calls[v->sym] & BUSTER_TAPE_CALL_DEPRECATED) | cc->placed_count) != 0)
    {
        tape_cc_function_address_rare(cc, v);
    }
}

static __attribute__((noinline)) uint32_t tape_cc_decay_slow(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    uint32_t result = cls;
    if (cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_FUNCTION)
    {
        if (cls == TAPE_CLASS_FUNCTION)
        {
            tape_cc_function_address(cc, v);
        }
        // An array carries the qualifications of its elements, including those inherited from a record.
        const uint32_t inner = cc->types[v->type >> BUSTER_TAPE_TYPE_SHIFT].inner;
        const uint32_t element = cls == TAPE_CLASS_ARRAY ? tape_cc_qualify(cc, inner, tape_cc_own_qualifiers(v->type)) : v->type;
        const uint32_t to = tape_cc_pointer_to(cc, element);
        // An array in this frame through its slot (a variable length or an over-aligned one) loses its kind as it is
        // loaded: its register is marked (TapeCC.slot_regs, -Wreturn-stack-address, #4668).
        const bool slot = cls == TAPE_CLASS_ARRAY && v->kind == TAPE_VALUE_IND_SLOT;
        tape_cc_ready(cc, v);
        switch (v->kind)
        {
            // (A local's address is taken: -fstack-protector-strong's (#4251), read at the function's end, a store here.)
            case TAPE_VALUE_LOCAL: v->kind = TAPE_VALUE_ADDR_LOCAL; cc->guard_addressed = true; break;
            case TAPE_VALUE_GLOBAL: v->kind = TAPE_VALUE_ADDR_GLOBAL; break;
            case TAPE_VALUE_IND:
                if (v->reg == TAPE_RBP && v->index == 0)
                {
                    v->kind = TAPE_VALUE_ADDR_LOCAL;
                    cc->guard_addressed = true;
                }
                else
                {
                    tape_cc_collapse(cc, v);
                    v->kind = v->disp == 0 ? TAPE_VALUE_REG : TAPE_VALUE_REG_DISP;
                    // (The register's object, a global's array its IND kept the symbol of, for the fortify check: #4507.)
                    cc->decayed_reg = v->reg;
                    cc->decayed_sym = v->sym;
                }
                break;
            default: tape_cc_bail(cc, "an array or function value the path doesn't address"); break;
        }
        cc->slot_regs |= slot && (v->kind == TAPE_VALUE_REG || v->kind == TAPE_VALUE_REG_DISP) ? 1u << v->reg : 0u;
        cc->stack_arm |= slot && v->kind != TAPE_VALUE_REG && v->kind != TAPE_VALUE_REG_DISP;
        v->type = to;
        v->flags = 0;
        result = TAPE_CLASS_PTR;
    }
    else if (cls == TAPE_CLASS_BITFIELD)
    {
        tape_cc_bitfield_load(cc, v);
        result = tape_cc_class(cc, v->type);
    }
    else if (cls == TAPE_CLASS_UNSUPPORTED)
    {
        tape_cc_bail(cc, "a value of a type the path doesn't compute with (_Complex, __float128)");
        v->kind = TAPE_VALUE_IMM;
        v->type = BUSTER_TAPE_T_INT;
        v->imm = 0;
        result = TAPE_CLASS_I32;
    }
    else if ((tape_cc_own_qualifiers(v->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0 && ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
    {
        tape_cc_volatile_read(cc, v, cls);
    }
    return result;
}

// Whether a value is an array's or a function's designator, whose address clang knows isn't null: not a string
// literal, not a weak symbol (#3820). A designator loaded for its address is an IND that keeps its symbol
// (index 0, tape_cc_operand_ident_slow's GLOBAL_GOT case), so it counts as a global here too.
static bool tape_cc_designator_known(const TapeCC* cc, const TapeValue* v)
{
    const uint32_t cls = tape_cc_class(cc, v->type);
    const bool global = v->kind == TAPE_VALUE_GLOBAL || v->kind == TAPE_VALUE_GLOBAL_GOT ||
                        (v->kind == TAPE_VALUE_IND && v->index == 0 && v->sym < cc->compiled->sym_count);
    const bool string = v->kind == TAPE_VALUE_GLOBAL && v->sym == cc->compiled->section_syms[TAPE_SECTION_STRINGS];
    const bool weak = global && (cc->compiled->syms[v->sym].flags & BUSTER_TAPE_SYM_WEAK) != 0;
    return (cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_FUNCTION) && !string && !weak;
}

// A value about to be a truth, decayed: an array's or a function's designator there is -Wpointer-bool-conversion's.
static inline uint32_t tape_cc_decay_truth(TapeCC* cc, TapeValue* v)
{
    uint32_t cls = tape_cc_class(cc, v->type);
    if (__builtin_expect((cls >= TAPE_CLASS_F80) | ((v->type & BUSTER_TAPE_TYPE_VOLATILES) != 0), 0))
    {
        if ((cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_FUNCTION) && tape_cc_designator_known(cc, v))
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_POINTER_BOOL_CONVERSION, "an array or a function as a truth (-Wpointer-bool-conversion)");
        }
        cls = tape_cc_decay_slow(cc, v, cls);
    }
    return cls;
}

// (A volatile qualifier at any level takes the slow way, which reads a volatile object: one test of the handle, without
// a branch of its own, #4196.)
static inline uint32_t tape_cc_decay(TapeCC* cc, TapeValue* v)
{
    uint32_t cls = tape_cc_class(cc, v->type);
    if (__builtin_expect((cls >= TAPE_CLASS_F80) | ((v->type & BUSTER_TAPE_TYPE_VOLATILES) != 0), 0))
    {
        cls = tape_cc_decay_slow(cc, v, cls);
    }
    return cls;
}

// The address of a global as a value in `reg`: through the GOT for a symbol another module may define, in
// position-independent code.
static void tape_cc_global_address(TapeCC* cc, uint32_t reg, uint32_t sym, int32_t disp)
{
    const TapeObjSym* const symbol = cc->compiled->syms + sym;
    if (cc->pic && (symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_SECTION)) == 0)
    {
        tape_x_global(cc, 0x8b | BUSTER_TAPE_X_W, reg, sym, -4, R_X86_64_REX_GOTPCRELX);
        if (disp != 0)
        {
            tape_x_alu_ri(cc, TAPE_ALU_ADD, reg, disp, true);
        }
    }
    else
    {
        tape_x_global(cc, 0x8d | BUSTER_TAPE_X_W, reg, sym, (int64_t)disp - 4, R_X86_64_PC32);
    }
}

static inline uint32_t tape_cc_flags_jump_true(TapeCC* cc, uint32_t condition, uint32_t chain)
{
    uint32_t result = chain;
    if (condition == BUSTER_TAPE_CC_TRUE)
    {
        result = tape_cc_jump(cc, chain);
    }
    else if (condition != BUSTER_TAPE_CC_FALSE)
    {
        result = tape_cc_jump_if(cc, condition, chain);
    }
    return result;
}

// A condition as 0 or 1 in a general register.
static __attribute__((noinline)) void tape_cc_flags_to_reg(TapeCC* cc, TapeValue* v)
{
    const uint32_t condition = v->reg;
    const uint32_t reg = tape_cc_gp_alloc(cc);
    if (v->true_list == 0 && v->false_list == 0)
    {
        if (condition >= BUSTER_TAPE_CC_TRUE)
        {
            tape_x_mov_ri(cc, reg, condition == BUSTER_TAPE_CC_TRUE, true);
        }
        else
        {
            tape_x_rr(cc, (0x90u | condition) | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, reg);
            tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, reg, reg);
        }
    }
    else
    {
        const uint32_t true_list = tape_cc_flags_jump_true(cc, condition, v->true_list);
        tape_cc_patch_chain(cc, v->false_list, tape_cc_here(cc));
        tape_x_mov_ri(cc, reg, 0, true);
        const uint32_t end = tape_cc_jump(cc, 0);
        tape_cc_patch_chain(cc, true_list, tape_cc_here(cc));
        tape_x_mov_ri(cc, reg, 1, true);
        tape_cc_patch_chain(cc, end, tape_cc_here(cc));
    }
    v->kind = TAPE_VALUE_REG;
    v->reg = (uint8_t)reg;
    v->index = 0;
    v->flags = 0;
    v->imm = 0;
}

// A scalar value of a general class in a general register (its class unchanged). The value has decayed.
// (Six of ten are a local, sqlite3.c's 56,547: its load is its class's row with rbp for a base, which needs no look
// at the operand's form; the others take the switch.)
static void tape_cc_to_reg(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    const uint32_t load = tape_x_load_ops[cls];
    if (v->kind == TAPE_VALUE_LOCAL && (load & 0x0600u) == 0)
    {
        const uint32_t reg = tape_cc_gp_alloc(cc);
        BUSTER_TAPE_X_LOCAL(cc, load, reg, v);
        v->kind = TAPE_VALUE_REG;
        v->reg = (uint8_t)reg;
        v->index = 0;
        v->flags = 0;
    }
    else
    {
        switch (v->kind)
        {
            case TAPE_VALUE_REG:
                if (__builtin_expect(v->flags != 0, 0) && tape_class_in(cls, BUSTER_TAPE_CLASSES_NARROW))
                {
                    tape_cc_clean(cc, v, cls);
                }
                break;
            case TAPE_VALUE_IMM:
            {
                const uint32_t reg = tape_cc_gp_alloc(cc);
                const int64_t value = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE) ? v->imm : (int64_t)(uint32_t)v->imm;
                tape_x_mov_ri(cc, reg, value, false);
                v->kind = TAPE_VALUE_REG;
                v->reg = (uint8_t)reg;
                v->index = 0;
                v->flags = 0;
                break;
            }
            case TAPE_VALUE_IND_SLOT:
                tape_cc_reload(cc, v);
                __attribute__((fallthrough));
            case TAPE_VALUE_LOCAL:
            case TAPE_VALUE_GLOBAL:
            case TAPE_VALUE_IND:
            {
                const uint32_t reg = tape_cc_reuse_or_alloc(cc, v);
                tape_x_rm(cc, tape_x_load_ops[cls], reg, v, 0);
                tape_cc_free_index(cc, v, reg);
                v->kind = TAPE_VALUE_REG;
                v->reg = (uint8_t)reg;
                v->index = 0;
                v->flags = 0;
                break;
            }
            case TAPE_VALUE_FLAGS: tape_cc_flags_to_reg(cc, v); break;
            case TAPE_VALUE_ADDR_LOCAL:
            {
                const uint32_t reg = tape_cc_gp_alloc(cc);
                tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, reg, TAPE_RBP, v->disp);
                v->kind = TAPE_VALUE_REG;
                v->reg = (uint8_t)reg;
                v->flags = 0;
                break;
            }
            case TAPE_VALUE_ADDR_GLOBAL:
            {
                const uint32_t reg = tape_cc_gp_alloc(cc);
                tape_cc_global_address(cc, reg, v->sym, v->disp);
                v->kind = TAPE_VALUE_REG;
                v->reg = (uint8_t)reg;
                v->flags = 0;
                break;
            }
            case TAPE_VALUE_REG_DISP:
                tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, v->reg, v->reg, v->disp);
                v->kind = TAPE_VALUE_REG;
                v->flags = 0;
                break;
            default: tape_cc_bail(cc, "a value the path can't put in a register"); break;
        }
    }
}

// A floating value in an xmm register.
static void tape_cc_to_xmm(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    switch (v->kind)
    {
        case TAPE_VALUE_XMM: break;
        case TAPE_VALUE_IMM:
        {
            const uint32_t reg = tape_cc_xmm_alloc(cc);
            if (cls == TAPE_CLASS_F32)
            {
                const float narrow = tape_imm_float(cls, v->imm);
                uint32_t bits;
                memcpy(&bits, &narrow, 4);
                if (bits == 0)
                {
                    tape_x_rr(cc, 0x57 | BUSTER_TAPE_X_0F, reg, reg);
                }
                else
                {
                    tape_x_mov_ri(cc, TAPE_R11, bits, true);
                    tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, reg, TAPE_R11);
                }
            }
            else if (v->imm == 0)
            {
                tape_x_rr(cc, 0x57 | BUSTER_TAPE_X_0F, reg, reg);
            }
            else
            {
                tape_x_mov_ri(cc, TAPE_R11, v->imm, true);
                tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | BUSTER_TAPE_X_W, reg, TAPE_R11);
            }
            v->kind = TAPE_VALUE_XMM;
            v->reg = (uint8_t)reg;
            break;
        }
        case TAPE_VALUE_IND_SLOT:
            tape_cc_reload(cc, v);
            __attribute__((fallthrough));
        case TAPE_VALUE_LOCAL:
        case TAPE_VALUE_GLOBAL:
        case TAPE_VALUE_IND:
        {
            const uint32_t reg = tape_cc_xmm_alloc(cc);
            tape_x_rm(cc, tape_x_load_ops[cls], reg, v, 0);
            tape_cc_release(cc, v);
            v->kind = TAPE_VALUE_XMM;
            v->reg = (uint8_t)reg;
            v->index = 0;
            break;
        }
        default: tape_cc_bail(cc, "a value the path can't put in a vector register"); break;
    }
}

// The load of memory of class `from` into a general register as class `to` (a general class at least as wide): the
// class's own load, or for a 64-bit register a signed class's load that extends through the upper half.
static const uint16_t tape_x_extend_ops[2][TAPE_CLASS_COUNT] = {
    {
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
    },
    {
        [TAPE_CLASS_I8] = 0xbe | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W,
        [TAPE_CLASS_U8] = 0xb6 | BUSTER_TAPE_X_0F,
        [TAPE_CLASS_BOOL] = 0xb6 | BUSTER_TAPE_X_0F,
        [TAPE_CLASS_I16] = 0xbf | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W,
        [TAPE_CLASS_U16] = 0xb7 | BUSTER_TAPE_X_0F,
        [TAPE_CLASS_I32] = 0x63 | BUSTER_TAPE_X_W,
        [TAPE_CLASS_U32] = 0x8b,
        [TAPE_CLASS_I64] = 0x8b | BUSTER_TAPE_X_W,
        [TAPE_CLASS_U64] = 0x8b | BUSTER_TAPE_X_W,
        [TAPE_CLASS_PTR] = 0x8b | BUSTER_TAPE_X_W,
        [TAPE_CLASS_F32] = 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F3,
        [TAPE_CLASS_F64] = 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2,
    },
};

static inline uint32_t tape_x_extend_op(uint32_t from, uint32_t to)
{
    return tape_x_extend_ops[tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE)][from];
}

// A general value loaded into `reg` as class `to`, whatever register it was in; its own registers are released.
// The caller owns `reg`, and no other value's register is disturbed.
static void tape_cc_load_into(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t reg)
{
    const bool wide = tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE);
    if (v->kind == TAPE_VALUE_LOCAL && tape_class_in(from, BUSTER_TAPE_CLASSES_GP))
    {
        // A local, half of sqlite3.c's arguments: its class's row with rbp for a base (or its home's register); it
        // holds no temporary.
        BUSTER_TAPE_X_LOCAL(cc, tape_x_extend_ops[wide][from], reg, v);
    }
    else
    {
        switch (v->kind)
        {
            case TAPE_VALUE_IMM:
                tape_x_mov_ri(cc, reg, wide ? v->imm : (int64_t)(uint32_t)v->imm, true);
                break;
            case TAPE_VALUE_IND_SLOT:
                // The pointer through `reg` itself.
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, TAPE_RBP, (int32_t)v->sym);
                tape_x_rb(cc, tape_x_extend_op(from, to), reg, reg, v->disp);
                break;
            case TAPE_VALUE_IND:
                if (__builtin_expect(v->index == 0 && v->reg != TAPE_RSP, 1))
                {
                    tape_x_rb_any(cc, tape_x_extend_ops[wide][from], reg, v->reg, v->disp, 0u);
                    cc->gp_free |= (1u << v->reg) & BUSTER_TAPE_GP_TEMPS;
                    break;
                }
                __attribute__((fallthrough));
            case TAPE_VALUE_LOCAL:
            case TAPE_VALUE_GLOBAL:
                tape_x_rm(cc, tape_x_extend_op(from, to), reg, v, 0);
                tape_cc_release(cc, v);
                break;
            case TAPE_VALUE_REG:
            {
                const uint32_t source = v->reg;
                if (tape_class_in(from, BUSTER_TAPE_CLASSES_NARROW) && v->flags != 0)
                {
                    tape_cc_clean(cc, v, from);
                }
                if (wide && tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED) && !tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE))
                {
                    tape_x_rr(cc, 0x63 | BUSTER_TAPE_X_W, reg, source);
                }
                else if (wide && !tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE))
                {
                    // An unsigned 32-bit value: the move clears the upper half whether or not it was dirty.
                    tape_x_rr(cc, 0x8b, reg, source);
                }
                else if (source != reg)
                {
                    tape_x_rr(cc, 0x8b | (tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE) ? BUSTER_TAPE_X_W : 0u), reg, source);
                }
                cc->gp_free |= 1u << source;
                break;
            }
            case TAPE_VALUE_FLAGS:
            {
                // Materialized in a register of its own, then moved: rare (the callers materialize conditions early).
                tape_cc_flags_to_reg(cc, v);
                if (v->reg != reg)
                {
                    tape_x_rr(cc, 0x8b, reg, v->reg);
                }
                cc->gp_free |= 1u << v->reg;
                break;
            }
            case TAPE_VALUE_ADDR_LOCAL:
                tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, reg, TAPE_RBP, v->disp);
                break;
            case TAPE_VALUE_ADDR_GLOBAL:
                tape_cc_global_address(cc, reg, v->sym, v->disp);
                break;
            case TAPE_VALUE_REG_DISP:
                tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, reg, v->reg, v->disp);
                cc->gp_free |= 1u << v->reg;
                break;
            default: tape_cc_bail(cc, "a value the path can't put in a register"); break;
        }
    }
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
}

// ---------------------------------------------------------------------------------------------------------------------
// Conditions.

// tape_cc_to_flags' cases that make code: a value in a register or in memory tested against zero.
static __attribute__((noinline)) void tape_cc_to_flags_code(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    if (tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
    {
        if (v->kind == TAPE_VALUE_IND_SLOT)
        {
            tape_cc_reload(cc, v);
        }
        if (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
        {
            tape_x_alu_mi(cc, TAPE_ALU_CMP, v, 0, tape_class_sizes[cls]);
        }
        else
        {
            tape_cc_to_reg(cc, v, cls);
            tape_x_rr(cc, 0x85 | (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE) ? BUSTER_TAPE_X_W : 0u), v->reg, v->reg);
        }
        tape_cc_release(cc, v);
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = TAPE_CC_NE;
        v->index = 0;
        v->flags = 0;
        v->imm = 0;
        v->type = BUSTER_TAPE_T_INT;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
    {
        // x != 0.0, true for a NaN: not equal, or unordered.
        tape_cc_to_xmm(cc, v, cls);
        const uint32_t zero = tape_cc_xmm_alloc(cc);
        tape_x_rr(cc, 0x57 | BUSTER_TAPE_X_0F, zero, zero);
        tape_x_rr(cc, 0x2e | BUSTER_TAPE_X_0F | (cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_66 : 0u), v->reg, zero);
        cc->xmm_free |= (1u << zero) | (1u << v->reg);
        const uint32_t unordered = tape_cc_jump_if(cc, TAPE_CC_P, 0);
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = TAPE_CC_NE;
        v->index = 0;
        v->flags = 0;
        v->true_list = unordered;
        v->false_list = 0;
        v->type = BUSTER_TAPE_T_INT;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX))
    {
        tape_cc_complex_to_flags(cc, v, cls);
    }
    else
    {
        // A long double's, or a value that is no condition (c_tape_f80.c).
        tape_cc_f80_to_flags(cc, v, cls);
    }
}

// A scalar value as a condition "it isn't zero". The value has decayed. (A condition already, a constant and an
// non-weak address make no code and are answered here, with no frame; the rest is the call at the end, which is this
// function's last act on every path that takes it. An undefined weak function's address can be null, so it takes
// the same runtime test as a pointer stored in an object.)
static void tape_cc_to_flags(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    const uint32_t kind = v->kind;
    if (kind == TAPE_VALUE_FLAGS)
    {
        v->type = BUSTER_TAPE_T_INT;
    }
    else if (kind == TAPE_VALUE_IMM)
    {
        const bool truth = tape_cc_imm_truth(cc, v, cls);
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = (uint8_t)(truth ? BUSTER_TAPE_CC_TRUE : BUSTER_TAPE_CC_FALSE);
        v->imm = 0;
        v->type = BUSTER_TAPE_T_INT;
    }
    else if (kind == TAPE_VALUE_ADDR_LOCAL ||
             (kind == TAPE_VALUE_ADDR_GLOBAL && (cc->compiled->syms[v->sym].flags & BUSTER_TAPE_SYM_WEAK) == 0))
    {
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = BUSTER_TAPE_CC_TRUE;
        v->imm = 0;
        v->type = BUSTER_TAPE_T_INT;
    }
    else
    {
        tape_cc_to_flags_code(cc, v, cls);
    }
    if (__builtin_expect((cc->last & (BUSTER_TAPE_LAST_ADDRESS | BUSTER_TAPE_LAST_CONSTANT_TRUTH)) != 0, 0))
    {
        // An address clang knows isn't null, or a value whose truth it knows, as a truth (-Wpointer-bool-conversion,
        // -Wtautological-constant-compare, #3820).
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_POINTER_BOOL_CONVERSION | BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_CONSTANT_COMPARE | BUSTER_C_TAPE_QUIET_INT_IN_BOOL_CONTEXT, "a truth clang knows: an address, a conditional of nonzero constants, a shift of 0");
    }
}

// The jump taken where the condition on top is false: the chain of every such jump, the true ones bound here.
static uint32_t tape_cc_flags_branch_false(TapeCC* cc, const TapeValue* v)
{
    const uint32_t false_list = tape_cc_flags_jump_true(cc, v->reg ^ 1u, v->false_list);
    tape_cc_patch_chain(cc, v->true_list, tape_cc_here(cc));
    return false_list;
}

static uint32_t tape_cc_flags_branch_true(TapeCC* cc, const TapeValue* v)
{
    const uint32_t true_list = tape_cc_flags_jump_true(cc, v->reg, v->true_list);
    tape_cc_patch_chain(cc, v->false_list, tape_cc_here(cc));
    return true_list;
}

// The symbols of TapeCC.discarded, `used` of them in `table`, that the unit's object neither defines nor refers to
// yet: their flags in one gather (a symbol's flags are the last of the four bytes read, which stay inside its record).
static inline __mmask16 tape_cc_discarded_open(const TapeCC* cc, __m512i table, __mmask16 used)
{
    _Static_assert(sizeof(TapeObjSym) == 32u && offsetof(TapeObjSym, flags) >= 3u, "a symbol's flags are gathered as the top byte of four inside its record");
    const uint8_t* const base = (const uint8_t*)cc->compiled->syms + offsetof(TapeObjSym, flags) - 3u;
    const __m512i flags = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), used, _mm512_slli_epi32(table, 5), base, 1);
    const uint32_t settled = (uint32_t)(BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_REFERENCED | BUSTER_TAPE_SYM_TENTATIVE) << 24;
    return _mm512_mask_testn_epi32_mask(used, flags, _mm512_set1_epi32((int32_t)settled));
}

// A symbol's address no one uses, or a function or an object named and not read, for which the path writes nothing.
// The full pipeline's object refers to the symbol all the same, so in a link's unit (CTapeRequest.linked, #3817) the
// symbol is kept for the unit's end, unless the object defines it or refers to it already: a static one is marked
// referred to, so that a body set aside for its first use is compiled as the full pipeline compiles it
// (tape_cc_deferred_run). Not in code that isn't kept (TapeCC.dead: sizeof's operand, a constant condition's other
// arm, a constant initializer, whose value its reader keeps), where the full pipeline's object has no reference
// either, but for a hint's operand (TapeCC.hinted, #4207), which the full pipeline evaluates: there the symbol a load,
// an address or a call names is kept too (tape_x_global, tape_cc_dead_call). The table is one vector: a symbol is
// looked for in it with one comparison, and a full table first drops the symbols the object has defined or referred
// to since.
static __attribute__((noinline, cold)) void tape_cc_keep_symbol(TapeCC* cc, uint32_t index)
{
    TapeObjSym* const sym = cc->compiled->syms + index;
    if (cc->request->linked && cc->dead == cc->hinted && (sym->flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_REFERENCED | BUSTER_TAPE_SYM_TENTATIVE)) == 0)
    {
        if ((sym->flags & BUSTER_TAPE_SYM_STATIC) != 0)
        {
            sym->flags |= BUSTER_TAPE_SYM_REFERENCED;
        }
        else
        {
            __m512i table = _mm512_loadu_si512(cc->discarded);
            __mmask16 used = (__mmask16)((1u << cc->discarded_count) - 1u);
            const bool kept = _mm512_mask_cmpeq_epi32_mask(used, table, _mm512_set1_epi32((int32_t)index)) != 0;
            if (!kept && cc->discarded_count == BUSTER_TAPE_DISCARDED_MAX)
            {
                used = tape_cc_discarded_open(cc, table, used);
                table = _mm512_maskz_compress_epi32(used, table);
                _mm512_storeu_si512(cc->discarded, table);
                cc->discarded_count = (uint32_t)__builtin_popcount(used);
            }
            if (!kept && cc->discarded_count == BUSTER_TAPE_DISCARDED_MAX)
            {
                tape_cc_bail(cc, "a link's unit that discards more symbols' addresses than the path keeps");
            }
            else if (!kept)
            {
                cc->discarded[cc->discarded_count] = index;
                cc->discarded_count += 1;
            }
        }
    }
}

// The unit's end for those: a symbol the object still neither defines nor refers to is one the full pipeline's object
// refers to, and a link of the path's could pass where a link of that one fails for the symbol.
static __attribute__((noinline, cold)) void tape_cc_discarded_end(TapeCC* cc)
{
    const __mmask16 used = (__mmask16)((1u << cc->discarded_count) - 1u);
    if (tape_cc_discarded_open(cc, _mm512_loadu_si512(cc->discarded), used) != 0)
    {
        tape_cc_bail(cc, "a link's unit that discards the address of a symbol its object neither defines nor refers to");
    }
}

// A value no one uses that is no condition: its registers free. The tests are tape_cc_release's, written out so that a
// symbol or its address, which holds no register and which a link's unit keeps (tape_cc_keep_symbol), shares the
// vector register's test: 1,371 of sqlite3.c's 30,568 discards, and no other kind's path gains a test for them.
static inline __attribute__((always_inline)) void tape_cc_discard_value(TapeCC* cc, const TapeValue* v)
{
    const uint32_t kind = v->kind;
    if (((BUSTER_TAPE_KINDS_GP >> kind) & 1u) != 0)
    {
        uint32_t freed = 1u << v->reg;
        if (v->index != 0)
        {
            freed |= 1u << (v->index & 15u);
        }
        cc->gp_free |= freed & BUSTER_TAPE_GP_TEMPS;
    }
    else if ((((BUSTER_TAPE_KINDS_BIT(TAPE_VALUE_XMM) | BUSTER_TAPE_KINDS_SYMBOL) >> kind) & 1u) != 0)
    {
        if (kind == TAPE_VALUE_XMM)
        {
            cc->xmm_free |= 1u << v->reg;
        }
        else
        {
            tape_cc_keep_symbol(cc, v->sym);
        }
    }
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
}

// A discarded value whose type is volatile at some level (#4196): a volatile object's, an array's elements aside, is
// read all the same, once, as clang reads `(void)*p` and a comma's left operand, and the value read is what is
// discarded; one an assignment, ++ or -- left as its value isn't read (BUSTER_TAPE_VALUE_WRITTEN). A record's, which
// clang copies, leaves the path.
static __attribute__((noinline, cold)) void tape_cc_discard_volatile(TapeCC* cc, const TapeValue* v)
{
    TapeValue value = *v;
    const uint32_t cls = tape_cc_class(cc, value.type);
    const bool object = (tape_cc_own_qualifiers(value.type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0 && ((BUSTER_TAPE_KINDS_MEMORY >> value.kind) & 1u) != 0 &&
                        (value.flags & BUSTER_TAPE_VALUE_WRITTEN) == 0 && cls != TAPE_CLASS_ARRAY && cls != TAPE_CLASS_FUNCTION;
    if (object && cc->dead == 0)
    {
        if (cls == TAPE_CLASS_RECORD)
        {
            tape_cc_bail(cc, "a volatile record's value, discarded");
        }
        (void)tape_cc_decay_slow(cc, &value, cls);
    }
    else if (object)
    {
        // Code that isn't kept reads nothing, and says so (TapeCC.unseen, #4122); in a hint's operand the read is an
        // effect (#4207, tape_cc_volatile_read).
        cc->unseen = 1;
        if ((cc->hinted != 0) & (cc->unevaluated == 0))
        {
            tape_cc_hint_effect(cc);
        }
    }
    tape_cc_discard_value(cc, &value);
}

// A value no one uses: its registers free, a condition's jumps bound to here. Inline at every use: as a call, which the
// rule's test first made it at 22 uses, it cost a plain -c of sqlite3.c 0.6 M instructions on the 9700X, and with one
// test for a condition and a symbol in front, 0.37 M. A value of a type volatile at any level, which
// tape_cc_discard_volatile reads (#4196), shares the condition's test, as one bitwise or (a condition's type is int):
// the other kinds' path has the one test in front it had.
static inline __attribute__((always_inline)) void tape_cc_discard(TapeCC* cc, const TapeValue* v)
{
    if ((v->kind == TAPE_VALUE_FLAGS) | ((v->type & BUSTER_TAPE_TYPE_VOLATILES) != 0))
    {
        if (v->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_patch_chain(cc, v->true_list, tape_cc_here(cc));
            tape_cc_patch_chain(cc, v->false_list, tape_cc_here(cc));
        }
        else
        {
            tape_cc_discard_volatile(cc, v);
        }
    }
    else
    {
        tape_cc_discard_value(cc, v);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Bit-fields.

static inline void tape_cc_convert(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to_type);
static void tape_cc_wide_to_memory(TapeCC* cc, TapeValue* v);

// A storage run of 3 or 5 to 7 bytes (#4279): disjoint 1-, 2- and 4-byte loads touch every byte once, including a
// volatile run. The high part is read first because `reg` may be the address's own register.
static void tape_cc_bitfield_span_load(TapeCC* cc, const TapeValue* m, uint32_t span, uint32_t reg, uint32_t high)
{
    const uint32_t step = span > 4u ? 4u : 2u;
    const uint32_t tail = span - step;
    TapeValue upper = *m;
    upper.disp += (int32_t)step;
    if (tail == 3u)
    {
        TapeValue last = upper;
        last.disp += 2;
        tape_x_rm(cc, 0xb6 | BUSTER_TAPE_X_0F, high, &last, 0);
        tape_x_rr(cc, 0xc1, 4, high);
        tape_x_imm8(cc, 16);
        // The shifted high byte is above the word: a 16-bit or reads the word without another temporary.
        tape_x_rm(cc, 0x0b | BUSTER_TAPE_X_66, high, &upper, 0);
    }
    else
    {
        tape_x_rm(cc, (tail == 1u ? 0xb6u : 0xb7u) | BUSTER_TAPE_X_0F, high, &upper, 0);
    }
    tape_x_rm(cc, step == 4u ? 0x8bu : (0xb7u | BUSTER_TAPE_X_0F), reg, m, 0);
    tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, high);
    tape_x_imm8(cc, (int32_t)(8u * step));
    tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, high, reg);
}

// Whether a field's declared type is __int128 or unsigned __int128 itself (no enum's, whose handle is a copy at
// another index, and no aligned view's): its access is the 128-bit pair's below (#4246).
static inline bool tape_cc_bitfield_wide128(const TapeType* type)
{
    const uint32_t basic = type->inner >> BUSTER_TAPE_TYPE_SHIFT;
    return (type->inner & BUSTER_TAPE_TYPE_DEPTH) == 0 && (basic == TAPE_BASIC_INT128 || basic == TAPE_BASIC_UINT128);
}

// A 128-bit pair in two registers (`low`, `high`) shifted left or right by a count known at compile time, as the
// wide shifts shift a value's halves (tape_cc_binary's): shld and shrd within the pair, a count of 64 or more
// taking the other half and, for a right shift, the sign's copies (or 0) in `high`.
static void tape_cc_bitfield_pair_shl(TapeCC* cc, uint32_t low, uint32_t high, uint32_t count)
{
    if (count >= 64u)
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, high, low);
        if (count > 64u)
        {
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, high);
            tape_x_imm8(cc, (int32_t)(count - 64u));
        }
        tape_x_rr(cc, 0x31, low, low);
    }
    else if (count != 0)
    {
        tape_x_rr(cc, 0xa4 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, low, high);
        tape_x_imm8(cc, (int32_t)count);
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, low);
        tape_x_imm8(cc, (int32_t)count);
    }
}

static void tape_cc_bitfield_pair_shr(TapeCC* cc, uint32_t low, uint32_t high, uint32_t count, bool arithmetic)
{
    if (count >= 64u)
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, low, high);
        if (count > 64u)
        {
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, arithmetic ? 7u : 5u, low);
            tape_x_imm8(cc, (int32_t)(count - 64u));
        }
        if (arithmetic)
        {
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 7, high);
            tape_x_imm8(cc, 63);
        }
        else
        {
            tape_x_rr(cc, 0x31, high, high);
        }
    }
    else if (count != 0)
    {
        tape_x_rr(cc, 0xac | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, high, low);
        tape_x_imm8(cc, (int32_t)count);
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, arithmetic ? 7u : 5u, high);
        tape_x_imm8(cc, (int32_t)count);
    }
}

// `bytes` (1 to 8) bytes at `m` into `reg`, zero-extended: one load where the bytes are a whole piece, the span
// load's disjoint pieces otherwise (tape_cc_bitfield_span_load's).
static void tape_cc_bitfield_load_bytes(TapeCC* cc, const TapeValue* m, uint32_t bytes, uint32_t reg, uint32_t scratch)
{
    if (bytes >= 8u)
    {
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, reg, m, 0);
    }
    else if (bytes == 4u)
    {
        tape_x_rm(cc, 0x8b, reg, m, 0);
    }
    else if (bytes == 2u)
    {
        tape_x_rm(cc, 0xb7 | BUSTER_TAPE_X_0F, reg, m, 0);
    }
    else if (bytes == 1u)
    {
        tape_x_rm(cc, 0xb6 | BUSTER_TAPE_X_0F, reg, m, 0);
    }
    else
    {
        tape_cc_bitfield_span_load(cc, m, bytes, reg, scratch);
    }
}

// The low `bytes` (1 to 8) of `reg` stored at `m` in pieces, the register shifted down between them.
static void tape_cc_bitfield_store_bytes(TapeCC* cc, const TapeValue* m, uint32_t bytes, uint32_t reg)
{
    uint32_t done = 0;
    while (done < bytes)
    {
        TapeValue at = *m;
        at.disp += (int32_t)done;
        const uint32_t left = bytes - done;
        if (left >= 4u)
        {
            tape_x_rm(cc, 0x89, reg, &at, 0);
            done += 4u;
            if (done < bytes)
            {
                tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, reg);
                tape_x_imm8(cc, 32);
            }
        }
        else if (left >= 2u)
        {
            tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_66, reg, &at, 0);
            done += 2u;
            if (done < bytes)
            {
                tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, reg);
                tape_x_imm8(cc, 16);
            }
        }
        else
        {
            tape_x_rm(cc, 0x88 | BUSTER_TAPE_X_BYTE, reg, &at, 0);
            done += 1u;
        }
    }
}

// A bit-field of __int128 or unsigned __int128 (#4246): its unit's at most seventeen bytes loaded as a pair (the
// seventeenth byte of a packed field's contributes above the pair), the field shifted down and sign- or
// zero-extended from its width, as tape_cc_bitfield_load64 does in one register. Its value promotes as a narrower
// field's does (to int below 32 bits, to its declared type above), and above them is a frame object, as every
// 128-bit value the path holds is.
static __attribute__((noinline)) void tape_cc_bitfield_load128(TapeCC* cc, TapeValue* v)
{
    const TapeType* const type = cc->types + (v->type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t offset = type->bit_offset;
    const uint32_t width = type->bit_width;
    const uint32_t span = type->count != 0 ? type->count : type->size;
    const bool is_signed = (type->flags & BUSTER_TAPE_TYPE_SIGNED) != 0;
    tape_cc_ready(cc, v);
    const uint32_t low = tape_cc_gp_alloc(cc);
    const uint32_t scratch = tape_cc_gp_alloc(cc);
    const bool extra = span > 16u;
    if (extra)
    {
        TapeValue seventeenth = *v;
        seventeenth.disp += 16;
        tape_x_rm(cc, 0xb6 | BUSTER_TAPE_X_0F, scratch, &seventeenth, 0);
    }
    if (span > 8u)
    {
        TapeValue upper = *v;
        upper.disp += 8;
        tape_cc_bitfield_load_bytes(cc, &upper, span - 8u, TAPE_R11, scratch);
    }
    else
    {
        tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
    }
    if (span >= 8u)
    {
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, low, v, 0);
    }
    else
    {
        tape_cc_bitfield_load_bytes(cc, v, span, low, scratch);
    }
    tape_cc_free_index(cc, v, low);
    tape_cc_bitfield_pair_shr(cc, low, TAPE_R11, offset, false);
    if (extra && offset != 0 && offset + width > 128u)
    {
        // The seventeenth byte's bits land at pair bits 128 - offset and up, past the shift: in `high` alone
        // where that is past 64, else straddling both halves (the byte kept in a copy for the high part before
        // it is shifted).
        const uint32_t at = 128u - offset;
        if (at >= 64u)
        {
            if (at > 64u)
            {
                tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, scratch);
                tape_x_imm8(cc, (int32_t)(at - 64u));
            }
            tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, scratch, TAPE_R11);
        }
        else
        {
            const uint32_t copy = tape_cc_gp_alloc(cc);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, copy, scratch);
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, copy);
            tape_x_imm8(cc, (int32_t)(64u - at));
            tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, copy, TAPE_R11);
            cc->gp_free |= 1u << copy;
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, scratch);
            tape_x_imm8(cc, (int32_t)at);
            tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, scratch, low);
        }
    }
    if (width < 128u)
    {
        // The field's bits to the top and back: sign-extended for a signed field, masked for an unsigned one's
        // (its neighbours' bits in the unit are not its).
        tape_cc_bitfield_pair_shl(cc, low, TAPE_R11, 128u - width);
        tape_cc_bitfield_pair_shr(cc, low, TAPE_R11, 128u - width, is_signed);
    }
    v->kind = TAPE_VALUE_REG;
    v->reg = (uint8_t)low;
    v->index = 0;
    v->flags = 0;
    if (width < 32u || (width == 32u && is_signed))
    {
        v->type = BUSTER_TAPE_T_INT;
        cc->gp_free |= 1u << scratch;
    }
    else if (width == 32u)
    {
        v->type = BUSTER_TAPE_T_UINT;
        cc->gp_free |= 1u << scratch;
    }
    else
    {
        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, low, TAPE_RBP, slot);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot + 8);
        cc->gp_free |= (1u << low) | (1u << scratch);
        v->type = type->inner;
        v->kind = TAPE_VALUE_LOCAL;
        v->reg = TAPE_RBP;
        v->disp = slot;
    }
}

// The __int128 bit-field at `target` takes `value` (#4246): the value converted to the field's declared type and
// made an object, the unit loaded as a pair, the field's bits cleared and the value's shifted into them, the unit
// stored back over its own bytes only (a seventeenth byte of a packed field's keeps its other bits). The value's
// registers are released, as tape_cc_bitfield_store64 releases them.
static __attribute__((noinline)) void tape_cc_bitfield_store128(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t value_class)
{
    typedef unsigned __int128 TapeU128;
    const TapeType* const type = cc->types + (target->type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t offset = type->bit_offset;
    const uint32_t width = type->bit_width;
    const uint32_t span = type->count != 0 ? type->count : type->size;
    const uint32_t inner = type->inner;
    const uint32_t inner_class = tape_cc_class(cc, inner);
    if (value_class != inner_class)
    {
        tape_cc_convert(cc, value, value_class, inner);
    }
    tape_cc_wide_to_memory(cc, value);
    if (offset >= 128u)
    {
        tape_cc_bail(cc, "a 128-bit bit-field past its pair");
        return;
    }
    const TapeU128 mask = ((width >= 128u ? ~(TapeU128)0 : (((TapeU128)1 << width) - 1u)) << offset);
    const uint64_t mask_low = (uint64_t)mask;
    const uint64_t mask_high = (uint64_t)(mask >> 64);
    const bool extra = span > 16u && offset != 0 && offset + width > 128u;
    const uint64_t extra_mask = extra ? (uint64_t)(mask >> (128u - offset)) : 0u;
    tape_cc_ready(cc, target);
    tape_cc_ready(cc, value);
    const uint32_t unit_low = tape_cc_gp_alloc(cc);
    const uint32_t value_low = tape_cc_gp_alloc(cc);
    const uint32_t value_high = tape_cc_gp_alloc(cc);
    const uint32_t scratch = tape_cc_gp_alloc(cc);
    const uint32_t carry = extra ? tape_cc_gp_alloc(cc) : 0u;
    if (span > 8u)
    {
        TapeValue upper = *target;
        upper.disp += 8;
        tape_cc_bitfield_load_bytes(cc, &upper, span - 8u, TAPE_R11, scratch);
    }
    else
    {
        tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
    }
    if (span >= 8u)
    {
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, unit_low, target, 0);
    }
    else
    {
        tape_cc_bitfield_load_bytes(cc, target, span, unit_low, scratch);
    }
    {
        TapeValue value_upper = *value;
        value_upper.disp += 8;
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, value_low, value, 0);
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, value_high, &value_upper, 0);
    }
    if (extra)
    {
        // The value's bits past the pair, for the seventeenth byte: its pair shifted down past 128 - offset.
        const uint32_t at = 128u - offset;
        if (at >= 64u)
        {
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, carry, value_high);
            if (at > 64u)
            {
                tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, carry);
                tape_x_imm8(cc, (int32_t)(at - 64u));
            }
        }
        else
        {
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, carry, value_low);
            tape_x_rr(cc, 0xac | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, value_high, carry);
            tape_x_imm8(cc, (int32_t)at);
        }
        tape_x_alu_ri(cc, TAPE_ALU_AND, carry, (int32_t)extra_mask, false);
    }
    if (mask_low != UINT64_MAX)
    {
        tape_x_mov_ri(cc, scratch, (int64_t)~mask_low, true);
        tape_x_rr(cc, 0x21 | BUSTER_TAPE_X_W, scratch, unit_low);
    }
    if (mask_high != UINT64_MAX)
    {
        tape_x_mov_ri(cc, scratch, (int64_t)~mask_high, true);
        tape_x_rr(cc, 0x21 | BUSTER_TAPE_X_W, scratch, TAPE_R11);
    }
    tape_cc_bitfield_pair_shl(cc, value_low, value_high, offset);
    // The shifted value's bits past the field's top are the neighbours' bits in the unit, not the field's: mask
    // them off before the merge, as the width mask above cleared the field's own bits for their arrival. A half
    // the field covers whole was not cleared above, so its value replaces the unit's half there, never ORs into it.
    if (mask_low != UINT64_MAX)
    {
        tape_x_mov_ri(cc, scratch, (int64_t)mask_low, true);
        tape_x_rr(cc, 0x21 | BUSTER_TAPE_X_W, scratch, value_low);
        tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, value_low, unit_low);
    }
    else
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, unit_low, value_low);
    }
    if (mask_high != UINT64_MAX)
    {
        tape_x_mov_ri(cc, scratch, (int64_t)mask_high, true);
        tape_x_rr(cc, 0x21 | BUSTER_TAPE_X_W, scratch, value_high);
        tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, value_high, TAPE_R11);
    }
    else
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, value_high);
    }
    if (span >= 8u)
    {
        tape_cc_bitfield_store_bytes(cc, target, 8, unit_low);
    }
    else
    {
        tape_cc_bitfield_store_bytes(cc, target, span, unit_low);
    }
    if (span > 8u)
    {
        TapeValue upper = *target;
        upper.disp += 8;
        tape_cc_bitfield_store_bytes(cc, &upper, span - 8u, TAPE_R11);
    }
    if (extra)
    {
        TapeValue seventeenth = *target;
        seventeenth.disp += 16;
        tape_x_rm(cc, 0xb6 | BUSTER_TAPE_X_0F, TAPE_R11, &seventeenth, 0);
        tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_R11, (int32_t)~extra_mask & 0xff, false);
        tape_x_rr(cc, 0x09, carry, TAPE_R11);
        tape_x_rm(cc, 0x88 | BUSTER_TAPE_X_BYTE, TAPE_R11, &seventeenth, 0);
    }
    cc->gp_free |= (1u << unit_low) | (1u << value_low) | (1u << value_high) | (1u << scratch);
    if (extra)
    {
        cc->gp_free |= 1u << carry;
    }
}

// A bit-field in an 8-byte unit (a long's or a long long's, #3820): the unit's 64 bits loaded, the field shifted to the
// top and back down (arithmetically for a signed one), so that no mask needs a 64-bit constant. Its value is an int
// below 32 bits, as clang promotes it, an unsigned int at 32 for an unsigned field, and of the declared type above.
static __attribute__((noinline)) void tape_cc_bitfield_load64(TapeCC* cc, TapeValue* v)
{
    const TapeType* const type = cc->types + (v->type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t offset = type->bit_offset;
    const uint32_t width = type->bit_width;
    const bool is_signed = (type->flags & BUSTER_TAPE_TYPE_SIGNED) != 0;
    tape_cc_ready(cc, v);
    const uint32_t reg = tape_cc_reuse_or_alloc(cc, v);
    if (__builtin_expect(type->count != 0, 0))
    {
        tape_cc_bitfield_span_load(cc, v, type->count, reg, TAPE_R11);
    }
    else
    {
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, reg, v, 0);
    }
    tape_cc_free_index(cc, v, reg);
    if (64u - offset - width != 0)
    {
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, reg);
        tape_x_imm8(cc, (int32_t)(64u - offset - width));
    }
    // A signed field's int has its upper half zero, as every 32-bit register value's (#4681): one of 32 bits is its
    // bits shifted down logically, and a narrower one's 64-bit sar, which leaves its sign's copies there, is followed
    // by a 32-bit move.
    if (64u - width != 0)
    {
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, is_signed && width != 32u ? 7u : 5u, reg);
        tape_x_imm8(cc, (int32_t)(64u - width));
    }
    if (is_signed && width < 32u)
    {
        tape_x_rr(cc, 0x8b, reg, reg);
    }
    v->kind = TAPE_VALUE_REG;
    v->reg = (uint8_t)reg;
    v->index = 0;
    v->flags = 0;
    v->type = width < 32u || (width == 32u && is_signed) ? BUSTER_TAPE_T_INT : (width == 32u ? BUSTER_TAPE_T_UINT : type->inner);
    // (An enum's field: its value is the enum's to clang's warnings, #3820.)
    if (__builtin_expect(type->inner >= BUSTER_TAPE_ENUM_HANDLE, 0))
    {
        v->type = tape_cc_enum_view(cc, (uint32_t)(type - cc->types), v->type);
    }
}

static void tape_cc_bitfield_load(TapeCC* cc, TapeValue* v)
{
    const TapeType* const type = cc->types + (v->type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t unit = type->size;
    const uint32_t offset = type->bit_offset;
    const uint32_t width = type->bit_width;
    const bool is_signed = (type->flags & BUSTER_TAPE_TYPE_SIGNED) != 0;
    if (tape_cc_bitfield_wide128(type))
    {
        tape_cc_bitfield_load128(cc, v);
    }
    else if (unit == 8u)
    {
        tape_cc_bitfield_load64(cc, v);
    }
    else
    {
        tape_cc_ready(cc, v);
        const uint32_t reg = tape_cc_reuse_or_alloc(cc, v);
        static const uint16_t unit_loads[5] = { 0, 0xb6 | BUSTER_TAPE_X_0F, 0xb7 | BUSTER_TAPE_X_0F, 0, 0x8b };
        tape_x_rm(cc, unit_loads[unit], reg, v, 0);
        tape_cc_free_index(cc, v, reg);
        if (is_signed)
        {
            if (32u - offset - width != 0)
            {
                tape_x_rr(cc, 0xc1, 4, reg);
                tape_x_imm8(cc, (int32_t)(32u - offset - width));
            }
            if (32u - width != 0)
            {
                tape_x_rr(cc, 0xc1, 7, reg);
                tape_x_imm8(cc, (int32_t)(32u - width));
            }
        }
        else
        {
            if (offset != 0)
            {
                tape_x_rr(cc, 0xc1, 5, reg);
                tape_x_imm8(cc, (int32_t)offset);
            }
            if (offset + width < unit * 8u || width < 32u)
            {
                if (width < 32u)
                {
                    tape_x_alu_ri(cc, TAPE_ALU_AND, reg, (int32_t)((1u << width) - 1u), false);
                }
            }
        }
        v->kind = TAPE_VALUE_REG;
        v->reg = (uint8_t)reg;
        v->index = 0;
        v->flags = 0;
        v->type = width < 32u || is_signed ? BUSTER_TAPE_T_INT : BUSTER_TAPE_T_UINT;
        // (An enum's field: its value is the enum's to clang's warnings, #3820.)
        if (__builtin_expect(type->inner >= BUSTER_TAPE_ENUM_HANDLE, 0))
        {
            v->type = tape_cc_enum_view(cc, (uint32_t)(type - cc->types), v->type);
        }
    }
}

// The bit-field in an 8-byte unit at `target` takes `value` (#3820): the unit's other bits kept by a mask in a register
// of its own (the field's can need 64 bits), the value's shifted to the top and down to the field's place, which masks
// it too, and their or stored.
static __attribute__((noinline)) void tape_cc_bitfield_store64(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t value_class)
{
    const TapeType* const type = cc->types + (target->type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t offset = type->bit_offset;
    const uint32_t width = type->bit_width;
    const uint64_t mask = width >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << width) - 1u;
    tape_cc_ready(cc, target);
    uint32_t reg = 0;
    if (value->kind != TAPE_VALUE_IMM)
    {
        if (!tape_class_in(value_class, BUSTER_TAPE_CLASSES_WIDE))
        {
            tape_cc_convert(cc, value, value_class, tape_class_in(value_class, BUSTER_TAPE_CLASSES_SIGNED) ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG);
            value_class = TAPE_CLASS_I64;
        }
        tape_cc_to_reg(cc, value, value_class);
        reg = value->reg;
        if (64u - width != 0)
        {
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, reg);
            tape_x_imm8(cc, (int32_t)(64u - width));
        }
        if (64u - width - offset != 0)
        {
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, reg);
            tape_x_imm8(cc, (int32_t)(64u - width - offset));
        }
    }
    const uint32_t keep = tape_cc_gp_alloc(cc);
    const uint32_t span = type->count;
    if (__builtin_expect(span != 0, 0))
    {
        // (The unit's bytes in the record: tape_cc_bitfield_span_load, `keep` its scratch before its mask.)
        tape_cc_bitfield_span_load(cc, target, span, TAPE_R11, keep);
    }
    else
    {
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, target, 0);
    }
    tape_x_mov_ri(cc, keep, (int64_t)~(mask << offset), true);
    tape_x_rr(cc, 0x21 | BUSTER_TAPE_X_W, keep, TAPE_R11);
    if (value->kind == TAPE_VALUE_IMM)
    {
        const uint64_t bits = ((uint64_t)value->imm & mask) << offset;
        if (bits != 0)
        {
            tape_x_mov_ri(cc, keep, (int64_t)bits, true);
            tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, keep, TAPE_R11);
        }
    }
    else
    {
        tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, reg, TAPE_R11);
        cc->gp_free |= 1u << reg;
    }
    if (__builtin_expect(span != 0, 0))
    {
        // The same disjoint pieces as the load: no neighboring member and no byte written twice.
        const uint32_t step = span > 4u ? 4u : 2u;
        const uint32_t tail = span - step;
        TapeValue upper = *target;
        upper.disp += (int32_t)step;
        tape_x_rm(cc, step == 4u ? 0x89u : (0x89u | BUSTER_TAPE_X_66), TAPE_R11, target, 0);
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, TAPE_R11);
        tape_x_imm8(cc, (int32_t)(8u * step));
        tape_x_rm(cc, tail == 1u ? (0x88u | BUSTER_TAPE_X_BYTE) : (0x89u | BUSTER_TAPE_X_66), TAPE_R11, &upper, 0);
        if (tail == 3u)
        {
            upper.disp += 2;
            tape_x_rr(cc, 0xc1, 5, TAPE_R11);
            tape_x_imm8(cc, 16);
            tape_x_rm(cc, 0x88 | BUSTER_TAPE_X_BYTE, TAPE_R11, &upper, 0);
        }
    }
    else
    {
        tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, target, 0);
    }
    cc->gp_free |= 1u << keep;
}

// The bit-field at `target` takes `value` (a general value, decayed). The value's registers are released.
static void tape_cc_bitfield_store(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t value_class)
{
    const TapeType* const type = cc->types + (target->type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t unit = type->size;
    const uint32_t offset = type->bit_offset;
    const uint32_t width = type->bit_width;
    const uint32_t mask = width >= 32u ? 0xffffffffu : (1u << width) - 1u;
    // A store to an enum's field is a conversion to the enum (#3820).
    if (__builtin_expect(type->inner >= BUSTER_TAPE_ENUM_HANDLE, 0))
    {
        tape_cc_enum_conversion(cc, value->type, type->inner);
    }
    if (tape_cc_bitfield_wide128(type))
    {
        tape_cc_bitfield_store128(cc, target, value, value_class);
    }
    else if (unit == 8u)
    {
        tape_cc_bitfield_store64(cc, target, value, value_class);
    }
    else
    {
        static const uint16_t unit_loads[5] = { 0, 0xb6 | BUSTER_TAPE_X_0F, 0xb7 | BUSTER_TAPE_X_0F, 0, 0x8b };
        static const uint16_t unit_stores[5] = { 0, 0x88 | BUSTER_TAPE_X_BYTE, 0x89 | BUSTER_TAPE_X_66, 0, 0x89 };
        tape_cc_ready(cc, target);
        if (value->kind == TAPE_VALUE_IMM)
        {
            const uint32_t bits = ((uint32_t)value->imm & mask) << offset;
            if (unit == 1u && width == 1u)
            {
                // One bit of a byte: an and or an or on the byte itself.
                tape_x_alu_mi(cc, bits != 0 ? TAPE_ALU_OR : TAPE_ALU_AND, target, (int32_t)(bits != 0 ? bits : ~(mask << offset) & 0xffu), 1);
            }
            else
            {
                tape_x_rm(cc, unit_loads[unit], TAPE_R11, target, 0);
                tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_R11, (int32_t)~(mask << offset), false);
                if (bits != 0)
                {
                    tape_x_alu_ri(cc, TAPE_ALU_OR, TAPE_R11, (int32_t)bits, false);
                }
                tape_x_rm(cc, unit_stores[unit], TAPE_R11, target, 0);
            }
        }
        else
        {
            tape_cc_to_reg(cc, value, value_class);
            // The value's register is the scratch for its shifted bits: a copy where the value is still wanted isn't.
            const uint32_t reg = value->reg;
            if (width < 32u)
            {
                tape_x_alu_ri(cc, TAPE_ALU_AND, reg, (int32_t)mask, false);
            }
            if (offset != 0)
            {
                tape_x_rr(cc, 0xc1, 4, reg);
                tape_x_imm8(cc, (int32_t)offset);
            }
            tape_x_rm(cc, unit_loads[unit], TAPE_R11, target, 0);
            tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_R11, (int32_t)~(mask << offset), false);
            tape_x_rr(cc, 0x09, reg, TAPE_R11);
            tape_x_rm(cc, unit_stores[unit], TAPE_R11, target, 0);
            cc->gp_free |= 1u << reg;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Conversions.

static __attribute__((noinline)) void tape_cc_convert_float(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    const bool from_float = tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT);
    const bool to_float = tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT);
    // (A constant converted in the program's environment is converted by its code, tape_cc_fp_runtime.)
    // (Exact, it folds in __builtin_constant_p's argument there, tape_fp_convert_exact.)
    const bool runtime = tape_cc_fp_runtime(cc);
    if (v->kind == TAPE_VALUE_IMM && (!runtime || (__builtin_expect(cc->fp_query != 0, 0) && tape_fp_convert_exact(cc, v->imm, from, to))))
    {
        if (from_float && to_float)
        {
            // (A conversion to its own class keeps the constant: a float's signaling NaN too, #4252.)
            v->imm = from == to ? v->imm : (to == TAPE_CLASS_F32 ? tape_double_imm((double)(float)tape_imm_double(v->imm)) : tape_imm_quiet(v->imm));
        }
        else if (to_float)
        {
            // One rounding to the target type, as cvtsi2ss and cvtusi2ss make it: a float through a double would round
            // twice, and an integer between two floats, past 53 bits, could fall on the double that is their midpoint
            // (#4208).
            const bool from_unsigned = from == TAPE_CLASS_U64 || from == TAPE_CLASS_PTR;
            const double as_double = from_unsigned ? (double)(uint64_t)v->imm : (double)v->imm;
            const float as_float = from_unsigned ? (float)(uint64_t)v->imm : (float)v->imm;
            v->imm = tape_double_imm(to == TAPE_CLASS_F32 ? (double)as_float : as_double);
        }
        else
        {
            const double value = tape_imm_double(v->imm);
            if (to == TAPE_CLASS_BOOL)
            {
                v->imm = value != 0.0;
            }
            else if (!tape_double_truncates(to, value))
            {
                tape_cc_bail(cc, "a floating constant out of an integer's range");
            }
            else
            {
                v->imm = tape_imm_normalize(to, to == TAPE_CLASS_U64 || to == TAPE_CLASS_PTR ? (int64_t)(uint64_t)value : (int64_t)value);
            }
        }
    }
    else if (from_float && to_float)
    {
        tape_cc_to_xmm(cc, v, from);
        tape_x_rr(cc, 0x5a | BUSTER_TAPE_X_0F | (from == TAPE_CLASS_F32 ? BUSTER_TAPE_X_F3 : BUSTER_TAPE_X_F2), v->reg, v->reg);
    }
    else if (to_float)
    {
        const uint32_t prefix = to == TAPE_CLASS_F32 ? BUSTER_TAPE_X_F3 : BUSTER_TAPE_X_F2;
        if (v->kind == TAPE_VALUE_FLAGS || tape_class_in(from, BUSTER_TAPE_CLASSES_NARROW) || from == TAPE_CLASS_U32 || from == TAPE_CLASS_U64 || from == TAPE_CLASS_PTR ||
            ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) == 0)
        {
            tape_cc_to_reg(cc, v, from);
        }
        const uint32_t x = tape_cc_xmm_alloc(cc);
        if (from == TAPE_CLASS_U64 || from == TAPE_CLASS_PTR)
        {
            // Unsigned 64 bits: as signed where the top bit is clear; else half the value (its low bit kept), doubled.
            const uint32_t reg = v->reg;
            tape_x_rr(cc, 0x85 | BUSTER_TAPE_X_W, reg, reg);
            const uint32_t big = tape_cc_jump_if(cc, 8 /* S */, 0);
            tape_x_rr(cc, 0x2a | BUSTER_TAPE_X_0F | prefix | BUSTER_TAPE_X_W, x, reg);
            const uint32_t done = tape_cc_jump(cc, 0);
            tape_cc_patch_chain(cc, big, tape_cc_here(cc));
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, reg);
            tape_x_rr(cc, 0xd1 | BUSTER_TAPE_X_W, 5, TAPE_R11);
            tape_x_alu_ri(cc, TAPE_ALU_AND, reg, 1, false);
            tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, reg, TAPE_R11);
            tape_x_rr(cc, 0x2a | BUSTER_TAPE_X_0F | prefix | BUSTER_TAPE_X_W, x, TAPE_R11);
            tape_x_rr(cc, 0x58 | BUSTER_TAPE_X_0F | prefix, x, x);
            tape_cc_patch_chain(cc, done, tape_cc_here(cc));
        }
        else if (v->kind == TAPE_VALUE_REG)
        {
            const bool wide = from == TAPE_CLASS_I64 || from == TAPE_CLASS_U32;
            if (from == TAPE_CLASS_U32 && v->flags != 0)
            {
                tape_cc_clean(cc, v, from);
            }
            tape_x_rr(cc, 0x2a | BUSTER_TAPE_X_0F | prefix | (wide ? BUSTER_TAPE_X_W : 0u), x, v->reg);
        }
        else
        {
            // (An object through a spilled register, or an over-aligned local's, reloads its address first, #4676.)
            tape_cc_ready(cc, v);
            tape_x_rm(cc, 0x2a | BUSTER_TAPE_X_0F | prefix | (from == TAPE_CLASS_I64 ? BUSTER_TAPE_X_W : 0u), x, v, 0);
        }
        tape_cc_release(cc, v);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        v->kind = TAPE_VALUE_XMM;
        v->reg = (uint8_t)x;
        v->index = 0;
        v->flags = 0;
    }
    else if (to == TAPE_CLASS_BOOL)
    {
        if (v->kind == TAPE_VALUE_IMM)
        {
            tape_cc_to_xmm(cc, v, from);
        }
        tape_cc_to_flags(cc, v, from);
    }
    else
    {
        const uint32_t prefix = from == TAPE_CLASS_F32 ? BUSTER_TAPE_X_F3 : BUSTER_TAPE_X_F2;
        tape_cc_to_xmm(cc, v, from);
        const uint32_t x = v->reg;
        const uint32_t reg = tape_cc_gp_alloc(cc);
        if ((cc->function_features & BUSTER_C_TAPE_FEATURE_READ) == 0)
        {
            cc->function_features = tape_cc_target_unit(cc);
        }
        if ((cc->function_features & BUSTER_C_TAPE_FEATURE_AVX512F) != 0 && (to == TAPE_CLASS_U32 || to == TAPE_CLASS_U64 || to == TAPE_CLASS_PTR))
        {
            // An AVX-512F function's unsigned conversion is the instruction's own (#4847): out of range (negative,
            // NaN, Inf, past the max) gives the width's all-ones indefinite value, where the signed conversion
            // below truncates. EVEX.128 vcvttsd2usi/vcvttss2usi reg, xmm (map 1, opcode 78; pp F2 for double, F3
            // for float; W for a 64-bit destination), as Tier 0's unsigned-float templates emit.
            const uint32_t wide = to == TAPE_CLASS_U32 ? 0u : 1u;
            const uint32_t pp = from == TAPE_CLASS_F32 ? 2u : 3u;
            tape_x_byte(cc, 0x62);
            tape_x_byte(cc, (uint32_t)(((reg >> 3 & 1u) ^ 1u) << 7) | 0x40u | (uint32_t)(((x >> 3 & 1u) ^ 1u) << 5) | 0x10u | 1u);
            tape_x_byte(cc, (wide << 7) | 0x7cu | pp);
            tape_x_byte(cc, 0x08u);
            tape_x_byte(cc, 0x78u);
            tape_x_byte(cc, 0xc0u | ((reg & 7u) << 3) | (x & 7u));
        }
        else if (to == TAPE_CLASS_U64 || to == TAPE_CLASS_PTR)
        {
            // Unsigned 64 bits: as signed below 2^63; else 2^63 taken off before and its bit put back after.
            const uint32_t limit = tape_cc_xmm_alloc(cc);
            tape_x_mov_ri(cc, TAPE_R11, from == TAPE_CLASS_F32 ? 0x5f000000 : 0x43e0000000000000ll, true);
            tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | (from == TAPE_CLASS_F64 ? BUSTER_TAPE_X_W : 0u), limit, TAPE_R11);
            tape_x_rr(cc, 0x2e | BUSTER_TAPE_X_0F | (from == TAPE_CLASS_F64 ? BUSTER_TAPE_X_66 : 0u), x, limit);
            const uint32_t big = tape_cc_jump_if(cc, TAPE_CC_AE, 0);
            tape_x_rr(cc, 0x2c | BUSTER_TAPE_X_0F | prefix | BUSTER_TAPE_X_W, reg, x);
            const uint32_t done = tape_cc_jump(cc, 0);
            tape_cc_patch_chain(cc, big, tape_cc_here(cc));
            tape_x_rr(cc, 0x5c | BUSTER_TAPE_X_0F | prefix, x, limit);
            tape_x_rr(cc, 0x2c | BUSTER_TAPE_X_0F | prefix | BUSTER_TAPE_X_W, reg, x);
            tape_x_rr(cc, 0xba | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, 7, reg);
            tape_x_imm8(cc, 63);
            tape_cc_patch_chain(cc, done, tape_cc_here(cc));
            cc->xmm_free |= 1u << limit;
        }
        else
        {
            const bool wide = to == TAPE_CLASS_I64 || to == TAPE_CLASS_U32;
            tape_x_rr(cc, 0x2c | BUSTER_TAPE_X_0F | prefix | (wide ? BUSTER_TAPE_X_W : 0u), reg, x);
        }
        cc->xmm_free |= 1u << x;
        v->kind = TAPE_VALUE_REG;
        v->reg = (uint8_t)reg;
        v->index = 0;
        v->flags = (uint8_t)(tape_class_in(to, BUSTER_TAPE_CLASSES_NARROW) || to == TAPE_CLASS_U32 ? BUSTER_TAPE_VALUE_DIRTY : 0);
    }
    v->type = to_type;
}

static void tape_cc_convert_wide(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type);
// A 128-bit division, a shift by a count known at run time and the conversions with the floating types (c_tape_i128.c,
// included by c_tape_expr.c).
static void tape_cc_wide_divide(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t cls, uint32_t type);
static void tape_cc_wide_shift_variable(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t cls, uint32_t cb);
static void tape_cc_wide_convert_float(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type);
// _BitInt's conversions and stores (c_tape_bitint.c, included at this file's end).
static void tape_cc_convert_bitint(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type);
static void tape_cc_bitint_store(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t from);
static void tape_cc_half_store(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t from);

// __float128's conversions and operators (c_tape_f128.c, included by c_tape_expr.c after c_tape_i128.c).
static void tape_cc_convert_f128(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type);
static void tape_cc_binary_f128(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb);
static void tape_cc_f128_to_flags(TapeCC* cc, TapeValue* v);
static void tape_cc_f128_negate(TapeCC* cc, TapeValue* v);
static void tape_cc_wide_write(TapeCC* cc, TapeValue* target, TapeValue* v);

// The value converted to `to_type`, as C's cast and its implicit conversions do. The value has decayed; `from` is its
// class. Returns false, with nothing done, for a conversion to or from a 128-bit integer or a long double, which
// tape_cc_convert makes (tape_cc_convert_wide, which converts its 64-bit halves here, and tape_cc_convert_f80 behind it).
static bool tape_cc_convert_narrow(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to_type)
{
    bool done = true;
    const uint32_t to = tape_cc_class(cc, to_type);
    // (Two _BitInt types are one class: of two widths or signednesses, tape_cc_convert_bitint's conversion.)
    if (from == to && (to < TAPE_CLASS_BITINT || tape_cc_unqualified(v->type) == tape_cc_unqualified(to_type)))
    {
        v->type = to_type;
    }
    else if (to == TAPE_CLASS_VOID)
    {
        tape_cc_discard(cc, v);
        v->kind = TAPE_VALUE_VOID;
        v->type = to_type;
        v->flags = 0;
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_GP) && tape_class_in(to, BUSTER_TAPE_CLASSES_GP))
    {
        const uint32_t kind = v->kind;
        if (to == TAPE_CLASS_BOOL)
        {
            if (kind == TAPE_VALUE_IMM)
            {
                v->imm = v->imm != 0;
            }
            else if (__builtin_expect(cc->constant != 0, 0) && (kind == TAPE_VALUE_ADDR_GLOBAL || kind == TAPE_VALUE_ADDR_WIDE) &&
                     (cc->compiled->syms[v->sym].flags & BUSTER_TAPE_SYM_WEAK) == 0)
            {
                // A constant expression's address of a symbol that isn't weak, as a _Bool: 1, an arithmetic constant a
                // static initializer takes (#3820), whatever its offset (tests/checker/sources/0015.c).
                v->kind = TAPE_VALUE_IMM;
                v->imm = 1;
            }
            else
            {
                tape_cc_to_flags(cc, v, from);
            }
        }
        else if (kind == TAPE_VALUE_IMM)
        {
            v->imm = tape_imm_normalize(to, v->imm);
        }
        else if (kind == TAPE_VALUE_FLAGS)
        {
        }
        else if (tape_class_sizes[to] <= tape_class_sizes[from])
        {
            // Narrower or as wide: memory is read at its new width; a register keeps its bits, owed an extension
            // (as wide too: a signed char's register as an unsigned char holds the wrong upper bits).
            if (((BUSTER_TAPE_KINDS_MEMORY >> kind) & 1u) == 0)
            {
                tape_cc_to_reg(cc, v, from);
                if (tape_class_sizes[to] < tape_class_sizes[from] ? tape_class_sizes[to] <= 4u : tape_class_sizes[to] < 4u)
                {
                    v->flags |= BUSTER_TAPE_VALUE_DIRTY;
                }
            }
        }
        else if (((BUSTER_TAPE_KINDS_MEMORY >> kind) & 1u) != 0)
        {
            tape_cc_ready(cc, v);
            const uint32_t reg = tape_cc_reuse_or_alloc(cc, v);
            tape_x_rm(cc, tape_x_extend_op(from, to), reg, v, 0);
            tape_cc_free_index(cc, v, reg);
            v->kind = TAPE_VALUE_REG;
            v->reg = (uint8_t)reg;
            v->index = 0;
            v->flags = 0;
        }
        else
        {
            tape_cc_to_reg(cc, v, from);
            if (tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE) && !tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE))
            {
                if (tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED))
                {
                    tape_x_rr(cc, 0x63 | BUSTER_TAPE_X_W, v->reg, v->reg);
                }
                else if (v->flags != 0)
                {
                    tape_x_rr(cc, 0x8b, v->reg, v->reg);
                }
                v->flags = 0;
            }
        }
        if (to == TAPE_CLASS_U16 && tape_class_sizes[from] == 1u && tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED) && v->kind == TAPE_VALUE_REG)
        {
            // A signed char widened to an unsigned short: its register holds the sign's extension past 16 bits,
            // which an unsigned short's doesn't.
            v->flags |= BUSTER_TAPE_VALUE_DIRTY;
        }
        v->type = to_type;
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_SCALAR) && tape_class_in(to, BUSTER_TAPE_CLASSES_SCALAR))
    {
        // The general-register conversions above already handled pointers converted to integers or _Bool.
        if (from == TAPE_CLASS_PTR || to == TAPE_CLASS_PTR)
        {
            tape_cc_bail(cc, "a conversion between pointer and floating types");
        }
        else
        {
            tape_cc_convert_float(cc, v, from, to, to_type);
        }
    }
    else if (from == TAPE_CLASS_RECORD && to == TAPE_CLASS_RECORD)
    {
        if (!tape_cc_record_copy_compatible(cc, v->type, to_type))
        {
            tape_cc_bail(cc, "a conversion between different record types");
        }
        v->type = to_type;
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128) || tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128) ||
             tape_class_in(from, BUSTER_TAPE_CLASSES_COMPLEX) || tape_class_in(to, BUSTER_TAPE_CLASSES_COMPLEX) ||
             from == TAPE_CLASS_F80 || to == TAPE_CLASS_F80 || from == TAPE_CLASS_F128 || to == TAPE_CLASS_F128 || from == TAPE_CLASS_BITINT || to == TAPE_CLASS_BITINT)
    {
        done = false;
    }
    else
    {
        tape_cc_bail(cc, "a conversion the path doesn't make");
    }
    return done;
}

static inline void tape_cc_convert(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to_type)
{
    if (__builtin_expect(!tape_cc_convert_narrow(cc, v, from, to_type), 0))
    {
        tape_cc_convert_wide(cc, v, from, tape_cc_class(cc, to_type), to_type);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Stores.

// A 16-byte unaligned move's opcode word (movdqu, 0F 6F to a register, 0F 7F to memory): its VEX twin, vmovdqu, in a
// function whose target has AVX (#5118), whose AVX-512 code around it leaves ymm0 to ymm15 dirty, where the legacy
// form costs about 100 cycles on Sapphire, Emerald and Granite Rapids (tape_x_head).
static uint32_t tape_cc_move16(TapeCC* cc, bool store)
{
    if ((cc->function_features & BUSTER_C_TAPE_FEATURE_READ) == 0)
    {
        cc->function_features = tape_cc_target_unit(cc);
    }
    const uint32_t vex = (cc->function_features & BUSTER_C_TAPE_FEATURE_AVX) != 0 ? BUSTER_TAPE_X_VEX : 0u;
    return (store ? 0x7fu : 0x6fu) | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F | vex;
}

// `size` bytes copied from `source` to `target`, both objects in memory on the value stack or free of registers.
static __attribute__((noinline)) void tape_cc_copy_record(TapeCC* cc, TapeValue* target, TapeValue* source, uint32_t size)
{
    tape_cc_ready(cc, target);
    tape_cc_ready(cc, source);
    if (size <= 64u)
    {
        TapeValue from = *source;
        TapeValue to = *target;
        uint32_t done = 0;
        // A small record returned in two registers was just stored in separate eightbytes. A single wide
        // reload from that stack slot can't forward both stores. A native vector was stored in one piece.
        const bool split_local = size == 16u && from.kind == TAPE_VALUE_LOCAL && to.kind == TAPE_VALUE_LOCAL &&
                                 cc->types[from.type >> BUSTER_TAPE_TYPE_SHIFT].abi != BUSTER_TAPE_ABI_MEMORY;
        if (size >= 16u && !split_local && cc->xmm_free != 0)
        {
            // Borrow a free vector register for whole, possibly unaligned chunks. The tail stays within the record.
            const uint32_t reg = tape_cc_xmm_alloc(cc);
            const uint32_t load = tape_cc_move16(cc, false);
            const uint32_t store = tape_cc_move16(cc, true);
            do
            {
                tape_x_rm(cc, load, reg, &from, 0);
                tape_x_rm(cc, store, reg, &to, 0);
                from.disp += 16;
                to.disp += 16;
                done += 16u;
            } while (size - done >= 16u);
            cc->xmm_free |= 1u << reg;
        }
        while (done < size)
        {
            const uint32_t left = size - done;
            const uint32_t step = left >= 8u ? 8u : (left >= 4u ? 4u : (left >= 2u ? 2u : 1u));
            static const uint16_t loads[9] = { 0, 0xb6 | BUSTER_TAPE_X_0F, 0xb7 | BUSTER_TAPE_X_0F, 0, 0x8b, 0, 0, 0, 0x8b | BUSTER_TAPE_X_W };
            static const uint16_t stores[9] = { 0, 0x88 | BUSTER_TAPE_X_BYTE, 0x89 | BUSTER_TAPE_X_66, 0, 0x89, 0, 0, 0, 0x89 | BUSTER_TAPE_X_W };
            tape_x_rm(cc, loads[step], TAPE_R11, &from, 0);
            tape_x_rm(cc, stores[step], TAPE_R11, &to, 0);
            from.disp += (int32_t)step;
            to.disp += (int32_t)step;
            done += step;
        }
    }
    else
    {
        // rep movsb with rdi, rsi and rcx: whatever else holds them moves out first. Each is taken as it is evicted:
        // the next eviction, or an operand's reload, would otherwise move a value into a register just freed, which
        // the copy then overwrites.
        tape_cc_gp_evict(cc, TAPE_RDI);
        tape_cc_gp_take(cc, TAPE_RDI);
        tape_cc_gp_evict(cc, TAPE_RSI);
        tape_cc_gp_take(cc, TAPE_RSI);
        tape_cc_gp_evict(cc, TAPE_RCX);
        tape_cc_gp_take(cc, TAPE_RCX);
        tape_cc_ready(cc, target);
        tape_cc_ready(cc, source);
        // The source first into r11: the target's lea may then overwrite a register the source used.
        tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, source, 0);
        tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_RDI, target, 0);
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RSI, TAPE_R11);
        tape_x_mov_ri(cc, TAPE_RCX, size, true);
        tape_x_byte(cc, 0xf3);
        tape_x_byte(cc, 0xa4);
        cc->gp_free |= (1u << TAPE_RDI) | (1u << TAPE_RSI) | (1u << TAPE_RCX);
    }
}

// `size` bytes of zeros at `target` (LOCAL, GLOBAL or IND away from the zero loop's fixed registers).
static void tape_cc_zero(TapeCC* cc, const TapeValue* target, uint32_t size)
{
    if (size <= 128u)
    {
        TapeValue to = *target;
        uint32_t done = 0;
        while (done < size)
        {
            const uint32_t left = size - done;
            const uint32_t step = left >= 8u ? 8u : (left >= 4u ? 4u : (left >= 2u ? 2u : 1u));
            tape_x_mov_mi(cc, &to, 0, step);
            to.disp += (int32_t)step;
            done += step;
        }
    }
    else
    {
        // rep stosb with rdi, rcx and rax, each taken as it is evicted (as tape_cc_copy_record's).
        tape_cc_gp_evict(cc, TAPE_RDI);
        tape_cc_gp_take(cc, TAPE_RDI);
        tape_cc_gp_evict(cc, TAPE_RCX);
        tape_cc_gp_take(cc, TAPE_RCX);
        tape_cc_gp_evict(cc, TAPE_RAX);
        tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_RDI, target, 0);
        tape_x_rr(cc, 0x31, TAPE_RAX, TAPE_RAX);
        tape_x_mov_ri(cc, TAPE_RCX, size, true);
        tape_x_byte(cc, 0xf3);
        tape_x_byte(cc, 0xaa);
        cc->gp_free |= (1u << TAPE_RDI) | (1u << TAPE_RCX);
    }
}

// The object at `target` takes `value`, converted to its type. The value is consumed (its registers released);
// the target keeps its own. `to` and `from_class` are the target's and the value's classes, which a caller that has them
// gives (tape_cc_assign); tape_cc_store finds them.
static void tape_cc_store_classes(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t to, uint32_t from_class)
{
    const uint32_t to_type = target->type;
    const uint32_t target_kind = target->kind;
    const uint32_t value_kind = value->kind;
    // The plain store, two of three of sqlite3.c's 21,146: an object in the frame, or through a register alone, of a
    // general class whose store has no prefix (not 16 bits wide, not a _Bool) takes a constant, a register or another
    // such object, of a general class at least as wide. Its instructions are the classes' rows with the object's base
    // and offset: no conversion is owed, since a store keeps the low bytes of what it is given.
    const bool target_plain = target_kind == TAPE_VALUE_LOCAL || (target_kind == TAPE_VALUE_IND && target->index == 0 && target->reg != TAPE_RSP);
    const bool value_memory = value_kind == TAPE_VALUE_LOCAL || (value_kind == TAPE_VALUE_IND && value->index == 0 && value->reg != TAPE_RSP);
    const bool classes_plain = tape_class_in(to, BUSTER_TAPE_CLASSES_PLAIN_STORE) && tape_class_in(from_class, BUSTER_TAPE_CLASSES_GP);
    const uint32_t size = tape_class_sizes[to];
    if (target_plain && classes_plain && value_kind == TAPE_VALUE_IMM && (size < 8u || tape_imm_normalize(to, value->imm) == (int64_t)(int32_t)tape_imm_normalize(to, value->imm)))
    {
        // (A constant of another class is the object's class's first, as the conversion makes it.)
        if (from_class != to)
        {
            value->imm = tape_imm_normalize(to, value->imm);
            value->type = to_type;
        }
        const int32_t imm = (int32_t)value->imm;
        tape_x_rb_any(cc, size == 1u ? 0xc6u : (size == 8u ? 0xc7u | BUSTER_TAPE_X_W : 0xc7u), 0, target->reg, target->disp, BUSTER_TAPE_X_HOME(target));
        memcpy(cc->cp, &imm, 4);
        cc->cp += size == 1u ? 1 : 4;
    }
    else if (target_plain && classes_plain && (value_kind == TAPE_VALUE_REG || value_memory) && (from_class == to || size <= tape_class_sizes[from_class]))
    {
        if (value_memory)
        {
            // The value's load: into its own base where it has one to give, as tape_cc_to_reg chooses.
            const uint32_t reg = value_kind == TAPE_VALUE_IND && value->reg != TAPE_RBP ? value->reg : tape_cc_gp_alloc(cc);
            tape_x_rb_any(cc, tape_x_load_ops[from_class], reg, value->reg, value->disp, BUSTER_TAPE_X_HOME(value));
            value->kind = TAPE_VALUE_REG;
            value->reg = (uint8_t)reg;
            value->index = 0;
            value->flags = 0;
        }
        tape_x_rb_any(cc, tape_x_store_ops[to], value->reg, target->reg, target->disp, BUSTER_TAPE_X_HOME(target));
        cc->gp_free |= 1u << value->reg;
    }
    else
    {
        // A condition with jumps waiting is made a value before any other code: code made now would be on one path only.
        if (value->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, value);
        }
        uint32_t from = tape_cc_decay(cc, value);
        tape_cc_ready(cc, target);
        if (((BUSTER_TAPE_KINDS_MEMORY >> target->kind) & 1u) == 0)
        {
            tape_cc_bail(cc, "an assignment to something that isn't an object");
        }
        else if (__builtin_expect(to >= TAPE_CLASS_BITINT, 0))
        {
            // A _BitInt's (c_tape_bitint.c) or a 16-bit floating type's (#4252).
            if (to == TAPE_CLASS_BITINT)
            {
                tape_cc_bitint_store(cc, target, value, from);
            }
            else
            {
                tape_cc_half_store(cc, target, value, from);
            }
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_GP))
        {
            if (from != to)
            {
                // Only what the store can't do itself: a store takes the low bytes of anything as wide.
                if (!tape_class_in(from, BUSTER_TAPE_CLASSES_GP) || to == TAPE_CLASS_BOOL || tape_class_sizes[to] > tape_class_sizes[from] || value->kind == TAPE_VALUE_IMM)
                {
                    tape_cc_convert(cc, value, from, to_type);
                    from = to;
                }
            }
            const uint32_t size = tape_class_sizes[to];
            if (value->kind == TAPE_VALUE_IMM && (size < 8u || value->imm == (int64_t)(int32_t)value->imm))
            {
                tape_x_mov_mi(cc, target, (int32_t)value->imm, size);
            }
            else
            {
                if (value->kind != TAPE_VALUE_REG)
                {
                    tape_cc_to_reg(cc, value, from);
                }
                tape_x_rm(cc, tape_x_store_ops[to], value->reg, target, 0);
                cc->gp_free |= 1u << value->reg;
            }
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
        {
            if (from != to)
            {
                tape_cc_convert(cc, value, from, to_type);
            }
            if (value->kind == TAPE_VALUE_IMM)
            {
                if (to == TAPE_CLASS_F32)
                {
                    const float narrow = tape_imm_float(tape_cc_class(cc, value->type), value->imm);
                    int32_t bits;
                    memcpy(&bits, &narrow, 4);
                    tape_x_mov_mi(cc, target, bits, 4);
                }
                else if (value->imm == (int64_t)(int32_t)value->imm)
                {
                    tape_x_mov_mi(cc, target, (int32_t)value->imm, 8);
                }
                else
                {
                    tape_x_mov_ri(cc, TAPE_R11, value->imm, true);
                    tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, target, 0);
                }
            }
            else
            {
                tape_cc_to_xmm(cc, value, to);
                tape_x_rm(cc, tape_x_store_ops[to], value->reg, target, 0);
                cc->xmm_free |= 1u << value->reg;
            }
        }
        else if (to == TAPE_CLASS_RECORD)
        {
            if (!tape_cc_type_complete(cc, to_type) || (from == TAPE_CLASS_RECORD && !tape_cc_type_complete(cc, value->type)))
            {
                tape_cc_bail(cc, "an assignment of an incomplete record");
            }
            else if (from != TAPE_CLASS_RECORD || !tape_cc_record_copy_compatible(cc, value->type, to_type))
            {
                tape_cc_bail(cc, "an assignment between different record types");
            }
            else
            {
                // (A value clang may know, #4252: a declaration's initializer counts those stored.)
                cc->vector_known_stored += (uint32_t)(value->flags / BUSTER_TAPE_VALUE_KNOWN) & 1u;
                tape_cc_copy_record(cc, target, value, tape_cc_size(cc, to_type));
                tape_cc_release(cc, value);
                cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
            }
        }
        else if (to == TAPE_CLASS_BITFIELD)
        {
            // (A _Bool bit-field takes its value as a _Bool, 0 or 1, not the value's low bit, #3820.) A floating or
            // 128-bit value is converted to the field's declared type, not to int, whose range a wider or unsigned field
            // passes (#4682).
            const uint32_t declared = cc->types[to_type >> BUSTER_TAPE_TYPE_SHIFT].inner;
            const uint32_t declared_class = tape_cc_class(cc, declared);
            if (!tape_class_in(from, BUSTER_TAPE_CLASSES_GP) || (declared_class == TAPE_CLASS_BOOL && from != TAPE_CLASS_BOOL))
            {
                tape_cc_convert(cc, value, from, declared);
                from = declared_class;
                if (value->kind == TAPE_VALUE_FLAGS)
                {
                    tape_cc_flags_to_reg(cc, value);
                }
            }
            tape_cc_bitfield_store(cc, target, value, from);
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128))
        {
            if (!tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128))
            {
                tape_cc_convert_wide(cc, value, from, to, to_type);
            }
            tape_cc_wide_write(cc, target, value);
        }
        else if (to == TAPE_CLASS_F128)
        {
            // __float128's 16 bytes, converted to it first (c_tape_f128.c).
            if (from != TAPE_CLASS_F128)
            {
                tape_cc_convert_f128(cc, value, from, to, to_type);
            }
            tape_cc_wide_write(cc, target, value);
        }
        else if (to == TAPE_CLASS_F80)
        {
            if (from == TAPE_CLASS_F128)
            {
                tape_cc_convert_f128(cc, value, from, to, to_type);
                from = TAPE_CLASS_F80;
            }
            if (!tape_class_in(from, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX))
            {
                tape_cc_bail(cc, "an assignment to a long double of a value that isn't arithmetic");
            }
            else
            {
                if (tape_class_in(from, BUSTER_TAPE_CLASSES_COMPLEX))
                {
                    tape_cc_convert_complex(cc, value, from, TAPE_CLASS_F80, BUSTER_TAPE_T_LDOUBLE);
                    from = TAPE_CLASS_F80;
                }
                // Through the x87 stack, from whatever arithmetic type: fstp writes the value's ten bytes.
                tape_cc_f80_push(cc, value, from);
                tape_cc_ready(cc, target);
                tape_x_rm(cc, 0xdb, 7, target, 0);
            }
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_COMPLEX))
        {
            tape_cc_complex_store(cc, target, value, to, from);
        }
        else
        {
            tape_cc_bail(cc, "an assignment to an object of a type the path doesn't store");
        }
    }
}

static inline void tape_cc_store(TapeCC* cc, TapeValue* target, TapeValue* value)
{
    tape_cc_store_classes(cc, target, value, tape_cc_class(cc, target->type), tape_cc_class(cc, value->type));
}

// ---------------------------------------------------------------------------------------------------------------------
// Operators.

static inline uint32_t tape_class_promote(uint32_t cls)
{
    return tape_class_in(cls, BUSTER_TAPE_CLASSES_NARROW) ? (uint32_t)TAPE_CLASS_I32 : cls;
}

// On LP64 a promoted machine class fixes the width and signedness. Only the two 64-bit classes can still have
// different ranks. When a long long and an unsigned long meet, U64 already gives the unsigned variant.
static inline uint32_t tape_arithmetic_type(uint32_t cls, uint32_t left_type, uint32_t right_type)
{
    uint32_t type = tape_class_types[cls];
    if (cls == TAPE_CLASS_I64 || cls == TAPE_CLASS_U64)
    {
        const uint32_t left = (left_type >> BUSTER_TAPE_TYPE_SHIFT) - TAPE_BASIC_LLONG;
        const uint32_t right = (right_type >> BUSTER_TAPE_TYPE_SHIFT) - TAPE_BASIC_LLONG;
        _Static_assert(BUSTER_TAPE_T_LLONG - BUSTER_TAPE_T_LONG == BUSTER_TAPE_T_ULLONG - BUSTER_TAPE_T_ULONG, "both long long types are the same distance from long");
        type += (uint32_t)((left <= TAPE_BASIC_ULLONG - TAPE_BASIC_LLONG) | (right <= TAPE_BASIC_ULLONG - TAPE_BASIC_LLONG)) * (BUSTER_TAPE_T_LLONG - BUSTER_TAPE_T_LONG);
    }
    return type;
}

// A value for arithmetic at class `to` (I32, U32, I64 or U64), in a register; `from` is its general class.
static void tape_cc_arith_reg(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to)
{
    if (from == to || (tape_class_sizes[from] == tape_class_sizes[to] && v->kind != TAPE_VALUE_IMM))
    {
        if (v->kind != TAPE_VALUE_REG)
        {
            tape_cc_to_reg(cc, v, from);
        }
    }
    else
    {
        tape_cc_convert(cc, v, from, tape_class_types[to]);
        tape_cc_to_reg(cc, v, to);
    }
}

// Whether `v` can be an instruction's memory operand at class `to`: an object of that width. (A narrower one must
// be extended first.)
static inline bool tape_cc_direct_memory(const TapeValue* v, uint32_t from, uint32_t to)
{
    return ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0 && tape_class_sizes[from] == tape_class_sizes[to];
}

static const uint8_t tape_alu_of_token[TAPE_KIND_COUNT] = {
    [TAPE_PLUS] = TAPE_ALU_ADD,
    [TAPE_MINUS] = TAPE_ALU_SUB,
    [TAPE_AMP] = TAPE_ALU_AND,
    [TAPE_CARET] = TAPE_ALU_XOR,
    [TAPE_PIPE] = TAPE_ALU_OR,
};

// The condition code of a comparison operator, signed and unsigned.
static const uint8_t tape_cc_of_token[TAPE_KIND_COUNT][2] = {
    [TAPE_LT] = { TAPE_CC_L, TAPE_CC_B },
    [TAPE_GT] = { TAPE_CC_G, TAPE_CC_A },
    [TAPE_LE] = { TAPE_CC_LE, TAPE_CC_BE },
    [TAPE_GE] = { TAPE_CC_GE, TAPE_CC_AE },
    [TAPE_EQ] = { TAPE_CC_E, TAPE_CC_E },
    [TAPE_NE] = { TAPE_CC_NE, TAPE_CC_NE },
};

// A comparison with its operands exchanged.
static const uint8_t tape_token_swapped[TAPE_KIND_COUNT] = {
    [TAPE_LT] = TAPE_GT,
    [TAPE_GT] = TAPE_LT,
    [TAPE_LE] = TAPE_GE,
    [TAPE_GE] = TAPE_LE,
    [TAPE_EQ] = TAPE_EQ,
    [TAPE_NE] = TAPE_NE,
};

// A floating product made (c_tape_expr.c's contraction, #4451): its place marked where clang may fuse it.
static void tape_cc_fma_product(TapeCC* cc, uint32_t slot);
static void tape_cc_binary_float(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb);

// A sum or a difference of the last product made and another operand, fused as clang's (#4451, tape_cc_fma_operands
// chose it: TapeCC.fma_fuse says which operand is the product). The product's instruction is the last one made: it is
// taken back (its relocations too), its other operand is put in a register again, the sum's other operand is converted
// and loaded, and one VEX instruction makes the result in the product's register: vfmadd213 (p + c, c + p), vfmsub213
// (p - c) or vfnmadd213 (c - p), each `product's register = other operand * it +- c`. A left product that other code
// followed is made again from its operands' sources (tape_cc_fma_again). Code made since the choice (a packed operand's
// load) leaves the unit, and the sum is made unfused.
static void tape_cc_nops(TapeCC* cc, uint32_t count);

static __attribute__((noinline, cold)) void tape_cc_fma_fuse(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb)
{
    // (4: a compound assignment's product, taken back already, tape_cc_fma_take; 5: a left product unmade where it is,
    // tape_cc_fma_unmade.)
    const bool taken = cc->fma_fuse == 4u;
    const bool right = cc->fma_fuse == 2u || taken;
    const bool again = cc->fma_fuse == 3u;
    const bool unmade = cc->fma_fuse == 5u;
    cc->fma_fuse = 0;
    const bool moved = (uint32_t)(cc->cp - cc->text) != cc->fma_end || cc->compiled->reloc_counts[TAPE_SECTION_TEXT] != cc->fma_relocs_end;
    if (!again && !taken && !unmade && moved)
    {
        tape_cc_bail(cc, "a floating product's sum or difference, which clang fuses where the target has FMA (#4451)");
        tape_cc_binary_float(cc, token, a, b, ca, cb);
    }
    else
    {
        TapeValue* const product = right ? b : a;
        TapeValue* const other = right ? a : b;
        const uint32_t cls = right ? cb : ca;
        const uint32_t other_class = right ? ca : cb;
        const uint32_t type = tape_class_types[cls];
        TapeValue factor = cc->fma_b;
        if (again)
        {
            // The product's register is free for the first operand; both are loaded from their sources.
            cc->xmm_free |= 1u << product->reg;
            *product = cc->fma_a_source;
            tape_cc_to_xmm(cc, product, cls);
            factor = cc->fma_b_source;
            tape_cc_to_xmm(cc, &factor, cls);
        }
        else if (unmade)
        {
            // The product's instruction a nop of its length, where it is: its register holds the first operand still,
            // and the factor is loaded again.
            uint8_t* const at = cc->cp;
            cc->cp = cc->text + cc->fma_at;
            tape_cc_nops(cc, cc->fma_end - cc->fma_at);
            cc->cp = at;
            factor = cc->fma_b_source;
            tape_cc_to_xmm(cc, &factor, cls);
        }
        else if (!taken)
        {
            // The product's instruction is taken back; its other operand stays in its register, held while the sum's
            // is loaded, or its memory is loaded again.
            cc->cp = cc->text + cc->fma_at;
            cc->compiled->reloc_counts[TAPE_SECTION_TEXT] = cc->fma_relocs_at;
            if (factor.kind == TAPE_VALUE_XMM)
            {
                cc->xmm_free &= ~(1u << factor.reg);
            }
            else
            {
                tape_cc_to_xmm(cc, &factor, cls);
            }
        }
        if (other_class != cls)
        {
            tape_cc_convert(cc, other, other_class, type);
        }
        tape_cc_to_xmm(cc, other, cls);
        const uint32_t opcode = token == TAPE_PLUS ? 0xa9u : (right ? 0xadu : 0xabu);
        const uint32_t reg = product->reg;
        const uint32_t vvvv = factor.reg;
        const uint32_t rm = other->reg;
        uint8_t* const p = cc->cp;
        p[0] = 0xc4;
        p[1] = (uint8_t)((((reg >> 3) ^ 1u) << 7) | (1u << 6) | (((rm >> 3) ^ 1u) << 5) | 2u);
        p[2] = (uint8_t)(((cls == TAPE_CLASS_F64 ? 1u : 0u) << 7) | ((~vvvv & 15u) << 3) | 1u);
        p[3] = (uint8_t)opcode;
        p[4] = (uint8_t)(0xc0u | ((reg & 7u) << 3) | (rm & 7u));
        cc->cp = p + 5;
        cc->xmm_free |= 1u << factor.reg;
        tape_cc_release(cc, other);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        *a = (TapeValue){ .type = type, .kind = TAPE_VALUE_XMM, .reg = (uint8_t)reg };
    }
}

// A compound assignment's product to fuse (`x += a * b`, `x -= a * b`: clang's tryEmitFMulAdd takes the operation's
// right operand, #4451), before the object's value is loaded, which would follow it: taken back as tape_cc_fma_fuse
// takes a product back, its factor held in a register (TapeCC.fma_b), and the fusion told so (TapeCC.fma_fuse 4).
// Where code followed the product already (the object's address made again), nothing changes, and the fusion leaves.
static __attribute__((noinline, cold)) void tape_cc_fma_take(TapeCC* cc)
{
    const bool moved = (uint32_t)(cc->cp - cc->text) != cc->fma_end || cc->compiled->reloc_counts[TAPE_SECTION_TEXT] != cc->fma_relocs_end;
    if (cc->fma_fuse == 2u && !moved)
    {
        cc->cp = cc->text + cc->fma_at;
        cc->compiled->reloc_counts[TAPE_SECTION_TEXT] = cc->fma_relocs_at;
        TapeValue factor = cc->fma_b;
        if (factor.kind == TAPE_VALUE_XMM)
        {
            cc->xmm_free &= ~(1u << factor.reg);
        }
        else
        {
            tape_cc_to_xmm(cc, &factor, tape_cc_class(cc, cc->values[cc->fma_slot].type));
        }
        cc->fma_b = factor;
        cc->fma_fuse = 4u;
    }
}

// An integer constant operand of a float's or a double's binary operation, which the usual arithmetic conversions make
// the other's type (#4726: `x + 16777217`, `d < 9007199254740993`, `*p += 16777217`): the conversion's check, as an
// assignment's. A long double holds every integer constant the path reads.
static __attribute__((noinline, cold)) void tape_cc_float_operand_check(TapeCC* cc, const TapeValue* a, const TapeValue* b, uint32_t ca, uint32_t cb)
{
    const uint32_t cls = ca == TAPE_CLASS_F64 || cb == TAPE_CLASS_F64 ? TAPE_CLASS_F64 : TAPE_CLASS_F32;
    const bool floating = tape_class_in(ca, BUSTER_TAPE_CLASSES_FLOAT) || tape_class_in(cb, BUSTER_TAPE_CLASSES_FLOAT);
    const TapeValue* const constant = a->kind == TAPE_VALUE_IMM && !tape_class_in(ca, BUSTER_TAPE_CLASSES_FLOAT) ? a : b;
    if (floating && !tape_class_in(tape_cc_class(cc, constant->type), BUSTER_TAPE_CLASSES_FLOAT))
    {
        tape_cc_conversion_check(cc, constant, tape_class_types[cls], 0u, BUSTER_TAPE_GATE_EVALUATED);
    }
}

static __attribute__((noinline)) void tape_cc_binary_float(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb)
{
    // (A double's under #pragma clang fp eval_method(double), tape_cc_fp_eval.)
    const uint32_t cls = ca == TAPE_CLASS_F64 || cb == TAPE_CLASS_F64 || tape_cc_fp_eval(cc) != 0 ? TAPE_CLASS_F64 : TAPE_CLASS_F32;
    const uint32_t type = tape_class_types[cls];
    const bool compare = token >= TAPE_LT && token <= TAPE_NE;
    // A float compared for equality with a double constant a float can't hold exactly: always false (always true for
    // !=), clang's -Wliteral-range (#3820). (A float written as a double with a cast isn't seen: narrower.)
    if ((token == TAPE_EQ || token == TAPE_NE) && ((ca == TAPE_CLASS_F32 && cb == TAPE_CLASS_F64 && b->kind == TAPE_VALUE_IMM) ||
                                                   (cb == TAPE_CLASS_F32 && ca == TAPE_CLASS_F64 && a->kind == TAPE_VALUE_IMM)))
    {
        const double constant = tape_imm_double(ca == TAPE_CLASS_F32 ? b->imm : a->imm);
        if ((double)(float)constant != constant)
        {
            tape_cc_bail_warning(cc, "a float compared with a double constant it can't hold (-Wliteral-range)");
        }
    }
    if (ca != cls)
    {
        tape_cc_convert(cc, a, ca, type);
    }
    if (cb != cls)
    {
        tape_cc_convert(cc, b, cb, type);
    }
    // (In __builtin_constant_p's argument in the program's environment an exact result folds, tape_fp_exact.)
    const bool runtime = tape_cc_fp_runtime(cc);
    if (a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM &&
        (!runtime || (__builtin_expect(cc->fp_query != 0, 0) && tape_fp_exact(cc, token, cls, tape_imm_double(a->imm), tape_imm_double(b->imm)))))
    {
        const double x = tape_imm_double(a->imm);
        const double y = tape_imm_double(b->imm);
        if (compare)
        {
            bool r = false;
            switch (token)
            {
                case TAPE_LT: r = x < y; break;
                case TAPE_GT: r = x > y; break;
                case TAPE_LE: r = x <= y; break;
                case TAPE_GE: r = x >= y; break;
                case TAPE_EQ: r = x == y; break;
                default: r = x != y; break;
            }
            a->type = BUSTER_TAPE_T_INT;
            a->imm = r;
        }
        else
        {
            double r = 0;
            switch (token)
            {
                case TAPE_PLUS: r = x + y; break;
                case TAPE_MINUS: r = x - y; break;
                case TAPE_STAR: r = x * y; break;
                case TAPE_SLASH: r = x / y; break;
                default: tape_cc_bail(cc, "an operator that floating operands don't have"); break;
            }
            if (r != r && x == x && y == y)
            {
                // An invalid operation's NaN (0/0, inf - inf): the positive one, as clang folds it; the host's
                // instruction made the negative one.
                r = __builtin_nan("");
            }
            a->imm = tape_double_imm(cls == TAPE_CLASS_F32 ? (double)(float)r : r);
            a->type = type;
        }
    }
    else if (compare)
    {
        // ucomis sets the flags as an unsigned comparison does, and all of ZF, PF, CF where unordered: `a > b` and
        // `a >= b` read them directly; `<` and `<=` are those with the operands exchanged; == and != also test PF.
        // An ordered comparison in the program's environment is comis, which a quiet NaN makes raise invalid too.
        const bool exchanged = token == TAPE_LT || token == TAPE_LE;
        TapeValue* const first = exchanged ? b : a;
        TapeValue* const second = exchanged ? a : b;
        tape_cc_to_xmm(cc, first, cls);
        tape_cc_ready(cc, second);
        const uint32_t signaling = runtime && token != TAPE_EQ && token != TAPE_NE;
        const uint32_t op = (0x2e + signaling) | BUSTER_TAPE_X_0F | (cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_66 : 0u);
        if (((BUSTER_TAPE_KINDS_MEMORY >> second->kind) & 1u) != 0)
        {
            tape_x_rm(cc, op, first->reg, second, 0);
        }
        else
        {
            tape_cc_to_xmm(cc, second, cls);
            tape_x_rr(cc, op, first->reg, second->reg);
        }
        tape_cc_release(cc, first);
        tape_cc_release(cc, second);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        a->kind = TAPE_VALUE_FLAGS;
        a->type = BUSTER_TAPE_T_INT;
        a->index = 0;
        a->flags = 0;
        a->true_list = 0;
        a->false_list = 0;
        if (token == TAPE_EQ)
        {
            // Equal and ordered: unordered goes to false.
            a->false_list = tape_cc_jump_if(cc, TAPE_CC_P, 0);
            a->reg = TAPE_CC_E;
        }
        else if (token == TAPE_NE)
        {
            a->true_list = tape_cc_jump_if(cc, TAPE_CC_P, 0);
            a->reg = TAPE_CC_NE;
        }
        else
        {
            a->reg = (uint8_t)(token == TAPE_GT || token == TAPE_LT ? TAPE_CC_A : TAPE_CC_AE);
        }
    }
    else
    {
        uint32_t op = 0;
        switch (token)
        {
            case TAPE_PLUS: op = 0x58; break;
            case TAPE_MINUS: op = 0x5c; break;
            case TAPE_STAR: op = 0x59; break;
            case TAPE_SLASH: op = 0x5e; break;
            default: tape_cc_bail(cc, "an operator that floating operands don't have"); break;
        }
        op |= BUSTER_TAPE_X_0F | (cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_F2 : BUSTER_TAPE_X_F3);
        const TapeValue a_source = *a;
        tape_cc_to_xmm(cc, a, cls);
        tape_cc_ready(cc, b);
        const TapeValue b_source = *b;
        if (((BUSTER_TAPE_KINDS_MEMORY >> b->kind) & 1u) == 0)
        {
            tape_cc_to_xmm(cc, b, cls);
        }
        // (A product's instruction, which a sum may take back to fuse: tape_cc_fma_fuse, #4451.)
        const uint32_t at = (uint32_t)(cc->cp - cc->text);
        const uint32_t relocs_at = cc->compiled->reloc_counts[TAPE_SECTION_TEXT];
        const TapeValue operand = *b;
        if (((BUSTER_TAPE_KINDS_MEMORY >> b->kind) & 1u) != 0)
        {
            tape_x_rm(cc, op, a->reg, b, 0);
        }
        else
        {
            tape_x_rr(cc, op, a->reg, b->reg);
        }
        // (The result's type before the product's mark, which keeps it: a qualified operand's, a const local's, would
        // read as a conversion that ends the contraction, and the sum would neither fuse nor leave, #4252.)
        a->type = type;
        if (token == TAPE_STAR)
        {
            cc->fma_at = at;
            cc->fma_end = (uint32_t)(cc->cp - cc->text);
            cc->fma_relocs_at = relocs_at;
            cc->fma_relocs_end = cc->compiled->reloc_counts[TAPE_SECTION_TEXT];
            cc->fma_slot = (uint32_t)(a - cc->values);
            cc->fma_reg = a->reg;
            cc->fma_b = operand;
            cc->fma_a_source = a_source;
            cc->fma_b_source = b_source;
            cc->fma_effects = cc->seq_mods + cc->calls;
            // The mark itself (#4919): after `a` took the product's type above, so a volatile left operand's
            // mark holds the product's type and can match at the sum (main's inline fields alone left it absent).
            tape_cc_fma_product(cc, cc->fma_slot);
        }
        tape_cc_release(cc, b);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
    }
}

// Multiplication, division, remainder and the shifts, of integers at class `cls`.

// Whether the divisor `b`, a const object at a constant place, is one clang folds to zero (#3820, -Wdivision-by-zero):
// a static one's bytes (one another module may preempt too, an IND that keeps its symbol) are its
// initializer's, read where they were written; a tentative one's, an undefined one's or a weak one's clang doesn't fold. An automatic
// one's binding says its initializer was the constant 0, an automatic aggregate's that its initializer was constants
// (wider: any element or member, a const volatile object too). Not through arithmetic, a cast or a unary operator,
// which clang folds as well (`1 / (k - 5)`).
static __attribute__((noinline, cold)) bool tape_cc_const_zero(const TapeCC* cc, const TapeValue* b, uint32_t cb)
{
    bool zero = b->kind == TAPE_VALUE_LOCAL;
    const bool symbol = b->kind == TAPE_VALUE_GLOBAL || (b->kind == TAPE_VALUE_IND && b->index == 0 && b->sym < cc->compiled->sym_count);
    if (symbol && tape_class_in(cb, BUSTER_TAPE_CLASSES_INTEGER))
    {
        const TapeObjSym* const object = cc->compiled->syms + b->sym;
        const uint8_t* const bytes = cc->compiled->sections[object->section].bytes;
        const uint32_t size = tape_class_sizes[cb];
        if ((object->flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_WEAK)) == BUSTER_TAPE_SYM_DEFINED && bytes != NULL && b->disp >= 0 && (uint64_t)b->disp + size <= object->size)
        {
            uint64_t value = 0;
            memcpy(&value, bytes + object->value + (uint64_t)b->disp, size);
            zero = value == 0;
        }
    }
    return zero;
}

static __attribute__((noinline)) void tape_cc_binary_special(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb, uint32_t cls)
{
    const bool wide = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE);
    const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
    const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
    if (token == TAPE_SHL || token == TAPE_SHR)
    {
        // The count in cl; the left operand's class is the result's.
        const uint32_t extension = token == TAPE_SHL ? 4u : (is_signed ? 7u : 5u);
        if (b->kind == TAPE_VALUE_IMM)
        {
            // A count the full pipeline questions: negative, or the left operand's width or more (#3820).
            if (__builtin_expect((tape_class_in(cb, BUSTER_TAPE_CLASSES_SIGNED) && b->imm < 0) || (uint64_t)b->imm >= (wide ? 64u : 32u), 0) && tape_cc_diagnosed(cc))
            {
                tape_cc_bail(cc, "a shift by a constant count the full pipeline questions");
            }
            tape_cc_arith_reg(cc, a, ca, cls);
            if (((uint64_t)b->imm & (wide ? 63u : 31u)) != 0)
            {
                tape_x_rr(cc, 0xc1 | w, extension, a->reg);
                tape_x_imm8(cc, (int32_t)((uint64_t)b->imm & (wide ? 63u : 31u)));
            }
        }
        else
        {
            // The count first, into rcx; then the left operand, which can't be in rcx any more.
            if (!(b->kind == TAPE_VALUE_REG && b->reg == TAPE_RCX))
            {
                tape_cc_gp_evict(cc, TAPE_RCX);
                tape_cc_ready(cc, b);
                TapeValue count = *b;
                tape_cc_gp_take(cc, TAPE_RCX);
                tape_cc_load_into(cc, &count, cb, cb, TAPE_RCX);
                tape_cc_gp_take(cc, TAPE_RCX);
                b->kind = TAPE_VALUE_REG;
                b->reg = TAPE_RCX;
                b->index = 0;
                b->flags = 0;
            }
            tape_cc_arith_reg(cc, a, ca, cls);
            tape_x_rr(cc, 0xd3 | w, extension, a->reg);
            cc->gp_free |= 1u << TAPE_RCX;
        }
    }
    else if (token == TAPE_STAR)
    {
        if (b->kind == TAPE_VALUE_IMM && b->imm == (int64_t)(int32_t)b->imm)
        {
            const int64_t factor = b->imm;
            tape_cc_arith_reg(cc, a, ca, cls);
            if (factor > 0 && (factor & (factor - 1)) == 0)
            {
                if (factor != 1)
                {
                    tape_x_rr(cc, 0xc1 | w, 4, a->reg);
                    tape_x_imm8(cc, __builtin_ctzll((uint64_t)factor));
                }
            }
            else
            {
                const bool small = factor == (int64_t)(int8_t)factor;
                tape_x_rr(cc, (small ? 0x6bu : 0x69u) | w, a->reg, a->reg);
                const int32_t value = (int32_t)factor;
                memcpy(cc->cp, &value, 4);
                cc->cp += small ? 1 : 4;
            }
        }
        else
        {
            tape_cc_arith_reg(cc, a, ca, cls);
            tape_cc_ready(cc, b);
            if (tape_cc_direct_memory(b, cb, cls))
            {
                tape_x_rm(cc, 0xaf | BUSTER_TAPE_X_0F | w, a->reg, b, 0);
            }
            else
            {
                tape_cc_arith_reg(cc, b, cb, cls);
                tape_x_rr(cc, 0xaf | BUSTER_TAPE_X_0F | w, a->reg, b->reg);
            }
            tape_cc_release(cc, b);
            cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        }
    }
    else
    {
        // Division and remainder: the dividend in rax (and rdx), the result in rax or rdx.
        const bool remainder = token == TAPE_PERCENT;
        if (__builtin_expect(b->kind == TAPE_VALUE_IMM && b->imm == 0, 0) && tape_cc_diagnosed(cc))
        {
            // -Wdivision-by-zero's (#3820).
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_DIVISION_BY_ZERO, "a division or a remainder by a constant zero");
        }
        // A const object's divisor, an element's or a member's of one at a constant place too: clang folds the value its
        // initializer gave (tape_cc_const_zero).
        if (__builtin_expect(((((uint32_t)(b->kind == TAPE_VALUE_GLOBAL) | ((uint32_t)(b->kind == TAPE_VALUE_IND) & (uint32_t)(b->sym != 0))) &
                               (uint32_t)((b->type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == BUSTER_TAPE_TYPE_CONST)) |
                              ((uint32_t)(b->kind == TAPE_VALUE_LOCAL) & (uint32_t)((b->sym & BUSTER_TAPE_LOCAL_CONST_ZERO) != 0))) != 0, 0) &&
            tape_cc_const_zero(cc, b, cb) && tape_cc_diagnosed(cc))
        {
            tape_cc_bail_warning(cc, "a division or a remainder by a const object clang folds to zero");
        }
        if (b->kind == TAPE_VALUE_IMM && !is_signed && b->imm > 0 && (b->imm & (b->imm - 1)) == 0)
        {
            tape_cc_arith_reg(cc, a, ca, cls);
            if (remainder)
            {
                if (b->imm - 1 == (int64_t)(int32_t)(b->imm - 1))
                {
                    tape_x_alu_ri(cc, TAPE_ALU_AND, a->reg, (int32_t)(b->imm - 1), wide);
                }
                else
                {
                    tape_x_mov_ri(cc, TAPE_R11, b->imm - 1, true);
                    tape_x_rr(cc, 0x21 | w, TAPE_R11, a->reg);
                }
            }
            else if (b->imm != 1)
            {
                tape_x_rr(cc, 0xc1 | w, 5, a->reg);
                tape_x_imm8(cc, __builtin_ctzll((uint64_t)b->imm));
            }
        }
        else
        {
            // The divisor somewhere that isn't rax or rdx; then the dividend into rax.
            tape_cc_arith_reg(cc, b, cb, cls);
            if (b->reg == TAPE_RAX || b->reg == TAPE_RDX)
            {
                const uint32_t old = b->reg;
                uint32_t to = TAPE_R11;
                const uint32_t candidates = cc->gp_free & ~((1u << TAPE_RAX) | (1u << TAPE_RDX));
                if (candidates != 0)
                {
                    to = (uint32_t)__builtin_ctz(candidates);
                    cc->gp_free &= ~(1u << to);
                }
                tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, to, old);
                cc->gp_free |= 1u << old;
                b->reg = (uint8_t)to;
            }
            tape_cc_ready(cc, a);
            if (!(a->kind == TAPE_VALUE_REG && a->reg == TAPE_RAX))
            {
                // Whatever else is in rax leaves; the dividend's own registers are a's to give up.
                if (((BUSTER_TAPE_KINDS_GP >> a->kind) & 1u) != 0 && (a->reg == TAPE_RAX || (a->index != 0 && (a->index & 15u) == TAPE_RAX)))
                {
                    TapeValue dividend = *a;
                    tape_cc_load_into(cc, &dividend, ca, cls, TAPE_RAX);
                }
                else
                {
                    tape_cc_gp_evict(cc, TAPE_RAX);
                    TapeValue dividend = *a;
                    tape_cc_load_into(cc, &dividend, ca, cls, TAPE_RAX);
                }
                tape_cc_gp_take(cc, TAPE_RAX);
                a->kind = TAPE_VALUE_REG;
                a->reg = TAPE_RAX;
                a->index = 0;
                a->flags = 0;
            }
            else
            {
                tape_cc_arith_reg(cc, a, ca, cls);
            }
            tape_cc_gp_evict(cc, TAPE_RDX);
            if (is_signed)
            {
                tape_x_byte(cc, wide ? 0x48 : 0x99);
                if (wide)
                {
                    tape_x_byte(cc, 0x99);
                }
            }
            else
            {
                tape_x_rr(cc, 0x31, TAPE_RDX, TAPE_RDX);
            }
            tape_x_rr(cc, 0xf7 | w, is_signed ? 7u : 6u, b->reg);
            if (b->reg != TAPE_R11)
            {
                cc->gp_free |= 1u << b->reg;
            }
            if (remainder)
            {
                cc->gp_free |= 1u << TAPE_RAX;
                tape_cc_gp_take(cc, TAPE_RDX);
                a->reg = TAPE_RDX;
            }
        }
    }
    a->flags = 0;
}

// Pointer arithmetic and comparison: p + i, i + p, p - i, p - q, and the comparisons of pointers.
// A string literal's address added to or compared (-Wstring-plus-int, -Wstring-compare), and an address clang knows
// isn't null compared with a null pointer constant (-Wtautological-pointer-compare): the unit leaves (#3820), but
// under -w, which turns all three off.
static __attribute__((noinline, cold)) void tape_cc_pointer_check(TapeCC* cc, uint32_t token, const TapeValue* a, const TapeValue* b)
{
    const bool a_str = tape_cc_string_address(cc, a);
    const bool b_str = tape_cc_string_address(cc, b);
    const bool strings = a_str || b_str;
    const bool null = (a->kind == TAPE_VALUE_IMM && a->imm == 0) || (b->kind == TAPE_VALUE_IMM && b->imm == 0);
    const bool compare = token >= TAPE_LT && token <= TAPE_NE;
    const bool known = tape_cc_address_known(cc, a) || tape_cc_address_known(cc, b);
    // (A string literal compared with a null constant isn't -Wstring-compare's.)
    if ((strings && (token == TAPE_PLUS || (compare && !null))) || ((token == TAPE_EQ || token == TAPE_NE) && null && known))
    {
        const uint32_t bare = a_str && !b_str && token == TAPE_PLUS ? tape_cc_unqualified(b->type) : 0u;
        const bool str_plus_said = a_str && !b_str && token == TAPE_PLUS && !cc->request->quiet &&
                                   (bare == BUSTER_TAPE_T_INT || bare == BUSTER_TAPE_T_UINT ||
                                    bare == BUSTER_TAPE_T_LONG || bare == BUSTER_TAPE_T_ULONG ||
                                    bare == BUSTER_TAPE_T_LLONG || bare == BUSTER_TAPE_T_ULLONG);
#if BUSTER_TAPE_REPORT
        if (str_plus_said)
        {
            tape_report_string_plus_pending(cc, bare);
        }
        else
#else
        cc->tape->bail_reportable |= str_plus_said && cc->bail == NULL;
#endif
        {
            tape_cc_bail_warning(cc, "a string literal added to or compared, or an address compared with null (-Wstring-plus-int, -Wstring-compare, -Wtautological-pointer-compare)");
        }
    }
}

// A character pointer added to a character literal (-Wstring-plus-char, #4729): the literal's value carries
// BUSTER_TAPE_VALUE_CHAR, and the pointer's pointee is a char type, as tape_cc_character_type has it. The unit
// leaves (#3820), but under -w, which turns the warning off. A string literal's own addition is the check above's
// (-Wstring-plus-int, as clang names it), which has already left by the time this is asked.
static __attribute__((noinline, cold)) void tape_cc_string_char_check(TapeCC* cc, const TapeValue* pointer)
{
    if (tape_cc_character_type(tape_cc_unqualified(tape_cc_pointee(cc, pointer->type))))
    {
        tape_cc_bail_warning(cc, "a character literal added to a character pointer (-Wstring-plus-char)");
    }
}

// A comparison of a pointer whose operands' types differ, the right one no null pointer constant (#3820): a pointer and
// an integer are clang's -Wpointer-integer-compare (== and !=) or its ordered comparison's warning, and pointers to
// types that aren't compatible, neither a void*, -Wcompare-distinct-pointer-types; each a warning -w turns off. (Its
// callers reach it with an integer alone, tape_cc_binary_pointer.)
static __attribute__((noinline, cold)) void tape_cc_pointer_compare_check(TapeCC* cc, uint32_t token, const TapeValue* a, const TapeValue* b, uint32_t ca, uint32_t cb)
{
    if (ca != TAPE_CLASS_PTR || cb != TAPE_CLASS_PTR)
    {
        tape_cc_bail_warning(cc, token == TAPE_EQ || token == TAPE_NE ? "a comparison of a pointer and an integer (-Wpointer-integer-compare)" : "an ordered comparison of a pointer and an integer");
    }
    else if (!tape_cc_pointees_compatible(cc, a->type, b->type) && !((token == TAPE_EQ || token == TAPE_NE) && (tape_cc_void_pointer(cc, a->type) || tape_cc_void_pointer(cc, b->type))))
    {
        // (The full pipeline lets a void pointer in an equality alone: its check, distinct pointers, is `!equality || !void`.)
        // (Below the pointee's own level a const makes another type: `char **` and `const char **`.)
        tape_cc_bail_warning(cc, "a comparison of pointers to distinct types (-Wcompare-distinct-pointer-types)");
    }
}

// GNU C gives void and function types a one-byte step. Use a harmless step after a refusal, since callers can
// finish the operation before they stop emitting, including shifts whose counts require a nonzero step.
static inline int64_t tape_cc_pointer_step(TapeCC* cc, uint32_t pointer)
{
    const uint32_t pointee = tape_cc_pointee(cc, pointer);
    int64_t size = 1;
    if (tape_cc_type_complete(cc, pointee))
    {
        size = tape_cc_size(cc, pointee);
    }
    else if (tape_cc_class(cc, pointee) != TAPE_CLASS_VOID)
    {
        tape_cc_bail(cc, "arithmetic on a pointer to an incomplete type");
    }
    return size;
}

// A constant expression's address of a symbol moved by an offset that passes 32 bits (#3820): clang's evaluator keeps
// the 64-bit offset, wrapping, and a static initializer's relocation adds it (tests/checker/sources/0019.c). The value
// is TAPE_VALUE_ADDR_WIDE, its offset in TapeCC.wide_offsets; a sum back within 32 bits is an address again. Wider: a
// wide address moved by an offset of 32 bits (the register's path, which leaves) and anything else done with one.
static __attribute__((cold, noinline)) void tape_cc_wide_address(TapeCC* cc, TapeValue* a, int64_t delta)
{
    int64_t base = a->disp;
    if (a->kind == TAPE_VALUE_ADDR_WIDE)
    {
        const uint32_t count = (uint32_t)a->disp;
        const uint32_t slot = count & (BUSTER_TAPE_WIDE_OFFSETS - 1u);
        base = cc->wide_offsets[slot];
        if (cc->wide_owners[slot] != count)
        {
            tape_cc_bail(cc, "more addresses of wide offsets at once than the path keeps");
        }
    }
    const int64_t sum = (int64_t)((uint64_t)base + (uint64_t)delta);
    if (sum == (int64_t)(int32_t)sum)
    {
        a->kind = TAPE_VALUE_ADDR_GLOBAL;
        a->disp = (int32_t)sum;
    }
    else
    {
        const uint32_t count = cc->wide_offset_count;
        const uint32_t slot = count & (BUSTER_TAPE_WIDE_OFFSETS - 1u);
        cc->wide_offsets[slot] = sum;
        cc->wide_owners[slot] = count;
        cc->wide_offset_count = count + 1u;
        a->kind = TAPE_VALUE_ADDR_WIDE;
        a->disp = (int32_t)count;
    }
    a->flags = 0;
}

// Whether `base`, a pointer about to step, is a bounded array's decayed address: the start of a global's or a frame
// object whose type is an array of a nonzero count. clang's step from one is -Warray-bounds-pointer-arithmetic's, off by
// default (#4526); a member's array, which may be a flexible array member's emulation, is no object's start of an array
// type here, and a zero-length or incomplete array is unbounded.
static bool tape_cc_bounded_array(const TapeCC* cc, const TapeValue* base)
{
    uint32_t type = 0;
    if (base->kind == TAPE_VALUE_ADDR_GLOBAL && base->disp == 0 && base->sym < cc->compiled->sym_count)
    {
        type = cc->compiled->syms[base->sym].type;
    }
    const uint32_t count = base->kind == TAPE_VALUE_ADDR_LOCAL ? (cc->frame_overflow ? cc->ident_capacity : cc->frame_count) : 0u;
    for (uint32_t i = 0; type == 0 && i < count; i += 1)
    {
        const TapeValue* const binding = cc->bindings + (cc->frame_overflow ? i : cc->frame_idents[i]);
        type = binding->kind == TAPE_VALUE_LOCAL && binding->reg == TAPE_RBP && binding->disp == base->disp ? binding->type : 0u;
    }
    return type != 0 && tape_cc_class(cc, type) == TAPE_CLASS_ARRAY && cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].count != 0 &&
           (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) == 0;
}

// A pointer's step by the integer constant `index` of class `cls` past the last possible element of `size` bytes (#4526),
// clang's -Warray-bounds of pointer arithmetic: as a subscript's (tape_cc_bounds_pointer), the step back's index negated
// in its width first (clang's IndexNegated: an unsigned constant's step back is negative, and quiet). Not from a bounded
// array's start (`base`, where it is known: tape_cc_bounded_array).
static __attribute__((noinline, cold)) void tape_cc_bounds_step(TapeCC* cc, const TapeValue* index, uint32_t cls, bool back, uint64_t size,
                                                                const TapeValue* base)
{
    const uint32_t bits = tape_class_sizes[cls] * 8u;
    const uint64_t mask = bits < 64u ? (UINT64_C(1) << bits) - 1u : UINT64_MAX;
    const uint64_t own = (uint64_t)index->imm & mask;
    const uint64_t value = back ? (UINT64_C(0) - own) & mask : own;
    const bool negative = (back || tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED)) && ((value >> (bits - 1u)) & 1u) != 0;
    const unsigned __int128 next = (unsigned __int128)(uint64_t)(value + 1u);
    if (!negative && size != 0 && ((next * size) >> 64) != 0 && tape_cc_diagnosed(cc) && !(base != NULL && tape_cc_bounded_array(cc, base)))
    {
        tape_cc_bail_warning(cc, "a pointer's constant step past its last possible element (-Warray-bounds)");
    }
}

// The mark of a slot array's decayed address in `v`'s register (TapeCC.slot_regs), which a comparison or a difference
// consumes (#4668).
static inline uint32_t tape_cc_slot_bit(const TapeValue* v)
{
    return v->kind == TAPE_VALUE_REG || v->kind == TAPE_VALUE_REG_DISP ? 1u << v->reg : 0u;
}

static __attribute__((noinline)) void tape_cc_binary_pointer(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb)
{
    if (__builtin_expect(cc->slot_regs != 0, 0) && ((token >= TAPE_LT && token <= TAPE_NE) || (token == TAPE_MINUS && ca == TAPE_CLASS_PTR && cb == TAPE_CLASS_PTR)))
    {
        cc->slot_regs &= ~(tape_cc_slot_bit(a) | tape_cc_slot_bit(b));
    }
    if (__builtin_expect((((BUSTER_TAPE_KINDS_ADDRESS >> a->kind) | (BUSTER_TAPE_KINDS_ADDRESS >> b->kind)) & 1u) != 0, 0))
    {
        tape_cc_pointer_check(cc, token, a, b);
    }
    if (token == TAPE_PLUS && ca != TAPE_CLASS_PTR)
    {
        const TapeValue swap = *a;
        *a = *b;
        *b = swap;
        const uint32_t c = ca;
        ca = cb;
        cb = c;
    }
    if (__builtin_expect(token == TAPE_PLUS && ca == TAPE_CLASS_PTR && b->kind == TAPE_VALUE_IMM && (b->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
    {
        tape_cc_string_char_check(cc, a);
    }
    if ((token == TAPE_PLUS || token == TAPE_MINUS) && ca == TAPE_CLASS_PTR && tape_class_in(cb, BUSTER_TAPE_CLASSES_INTEGER))
    {
        const uint32_t vla_pointee = tape_cc_pointee(cc, a->type);
        if (__builtin_expect(!tape_cc_type_complete(cc, vla_pointee) && tape_cc_is_variable(cc, vla_pointee), 0))
        {
            tape_cc_vla_pointer_add(cc, token, a, b, cb, vla_pointee);
        }
        else
        {
        const int64_t size = tape_cc_pointer_step(cc, a->type);
        if (b->kind == TAPE_VALUE_IMM)
        {
            // A step whose magnitude's next element passes 64 bits of address: the cold call decides clang's -Warray-bounds
            // of pointer arithmetic (#4526).
            const uint64_t magnitude = b->imm < 0 ? UINT64_C(0) - (uint64_t)b->imm : (uint64_t)b->imm;
            uint64_t end = 0;
            if (__builtin_expect(__builtin_mul_overflow(magnitude + 1u, (uint64_t)size, &end) | ((magnitude + 1u == 0) & (size != 0)), 0))
            {
                tape_cc_bounds_step(cc, b, cb, token == TAPE_MINUS, (uint64_t)size, a);
            }
            // (In 64 bits, wrapping, as the machine's and clang's evaluator's.)
            const uint64_t step = (uint64_t)b->imm * (uint64_t)size;
            const int64_t delta = (int64_t)(token == TAPE_PLUS ? step : UINT64_C(0) - step);
            if (a->kind == TAPE_VALUE_IMM)
            {
                a->imm = (int64_t)((uint64_t)a->imm + (uint64_t)delta);
            }
            else if (delta != (int64_t)(int32_t)delta)
            {
                if (__builtin_expect(cc->constant != 0, 0) && (a->kind == TAPE_VALUE_ADDR_GLOBAL || a->kind == TAPE_VALUE_ADDR_WIDE))
                {
                    tape_cc_wide_address(cc, a, delta);
                }
                else
                {
                    tape_cc_to_reg(cc, a, ca);
                    tape_x_mov_ri(cc, TAPE_R11, delta, true);
                    tape_x_rr(cc, 0x01 | BUSTER_TAPE_X_W, TAPE_R11, a->reg);
                }
            }
            else if (a->kind == TAPE_VALUE_ADDR_LOCAL || a->kind == TAPE_VALUE_ADDR_GLOBAL || a->kind == TAPE_VALUE_REG_DISP)
            {
                const int64_t disp = (int64_t)a->disp + delta;
                if (disp == (int64_t)(int32_t)disp)
                {
                    // A frame address's step, whose object the fortify check reads by where it started (#4507).
                    cc->step_from = a->disp;
                    cc->step_to = (int32_t)disp;
                    cc->step_valid = a->kind == TAPE_VALUE_ADDR_LOCAL;
                    a->disp = (int32_t)disp;
                }
                else if (__builtin_expect(cc->constant != 0, 0) && a->kind == TAPE_VALUE_ADDR_GLOBAL)
                {
                    tape_cc_wide_address(cc, a, delta);
                }
                else
                {
                    tape_cc_to_reg(cc, a, ca);
                    tape_x_alu_ri(cc, TAPE_ALU_ADD, a->reg, (int32_t)delta, true);
                }
            }
            else
            {
                // A global's array decayed to its register keeps its symbol through the step (#4507): no other register's
                // address does.
                const uint32_t object = a->kind == TAPE_VALUE_REG && a->reg == cc->decayed_reg && a->sym == cc->decayed_sym ? a->sym : 0u;
                tape_cc_to_reg(cc, a, ca);
                if (delta != 0)
                {
                    a->kind = TAPE_VALUE_REG_DISP;
                    a->disp = (int32_t)delta;
                    a->sym = object;
                }
            }
        }
        else
        {
            // The index as a 64-bit value, scaled; then the sum.
            if (cb != TAPE_CLASS_I64 && cb != TAPE_CLASS_U64)
            {
                tape_cc_convert(cc, b, cb, tape_class_in(cb, BUSTER_TAPE_CLASSES_SIGNED) || tape_class_in(cb, BUSTER_TAPE_CLASSES_NARROW) ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG);
            }
            tape_cc_to_reg(cc, b, TAPE_CLASS_I64);
            if (size != 1)
            {
                if ((size & (size - 1)) == 0)
                {
                    tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, b->reg);
                    tape_x_imm8(cc, __builtin_ctzll((uint64_t)size));
                }
                else
                {
                    const bool small = size == (int64_t)(int8_t)size;
                    tape_x_rr(cc, (small ? 0x6bu : 0x69u) | BUSTER_TAPE_X_W, b->reg, b->reg);
                    const int32_t value = (int32_t)size;
                    memcpy(cc->cp, &value, 4);
                    cc->cp += small ? 1 : 4;
                }
            }
            tape_cc_to_reg(cc, a, ca);
            tape_x_rr(cc, (token == TAPE_PLUS ? 0x01u : 0x29u) | BUSTER_TAPE_X_W, b->reg, a->reg);
            cc->gp_free |= 1u << b->reg;
        }
        }
    }
    else if (token == TAPE_MINUS && ca == TAPE_CLASS_PTR && cb == TAPE_CLASS_PTR &&
               !__builtin_expect(tape_cc_is_variable(cc, tape_cc_pointee(cc, a->type)) && tape_cc_vla_diff_pointee(cc, a->type), 0))
    {
        const int64_t size = tape_cc_pointer_step(cc, a->type);
        if (a->type != b->type)
        {
            (void)tape_cc_pointer_step(cc, b->type);
            if (!tape_cc_pointees_compatible(cc, a->type, b->type))
            {
                tape_cc_bail(cc, "subtraction of pointers to incompatible types");
            }
        }
        tape_cc_to_reg(cc, a, ca);
        tape_cc_ready(cc, b);
        if (((BUSTER_TAPE_KINDS_MEMORY >> b->kind) & 1u) != 0)
        {
            tape_x_rm(cc, 0x2b | BUSTER_TAPE_X_W, a->reg, b, 0);
        }
        else
        {
            tape_cc_to_reg(cc, b, cb);
            tape_x_rr(cc, 0x29 | BUSTER_TAPE_X_W, b->reg, a->reg);
        }
        tape_cc_release(cc, b);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        // b holds nothing now. It is still the top value, and the division's evictions below scan up to the top: a
        // stale b there was moved or spilled over the registers it once held, which by then hold other values.
        b->kind = TAPE_VALUE_VOID;
        if (size > 1 && (size & (size - 1)) == 0)
        {
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 7, a->reg);
            tape_x_imm8(cc, __builtin_ctzll((uint64_t)size));
        }
        else if (size > 1)
        {
            // rax = rax / size, signed: through rax and rdx.
            if (a->reg != TAPE_RAX)
            {
                tape_cc_gp_evict(cc, TAPE_RAX);
                tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, a->reg);
                cc->gp_free |= 1u << a->reg;
                tape_cc_gp_take(cc, TAPE_RAX);
                a->reg = TAPE_RAX;
            }
            tape_cc_gp_evict(cc, TAPE_RDX);
            tape_x_byte(cc, 0x48);
            tape_x_byte(cc, 0x99);
            tape_x_mov_ri(cc, TAPE_R11, size, true);
            tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 7, TAPE_R11);
        }
        a->type = BUSTER_TAPE_T_LONG;
    }
    else if (token == TAPE_MINUS && ca == TAPE_CLASS_PTR && cb == TAPE_CLASS_PTR)
    {
        tape_cc_vla_pointer_diff(cc, a, b);
    }
    else if (token >= TAPE_LT && token <= TAPE_NE && (!tape_class_in(ca, BUSTER_TAPE_CLASSES_GP) || !tape_class_in(cb, BUSTER_TAPE_CLASSES_GP)))
    {
        tape_cc_bail(cc, "a comparison of a pointer with an operand that is neither a pointer nor an integer");
    }
    else if (token >= TAPE_LT && token <= TAPE_NE)
    {
        // Pointers compare as unsigned 64-bit values; the other operand a pointer or an integer (a null constant).
        if (a->kind == TAPE_VALUE_IMM && b->kind != TAPE_VALUE_IMM)
        {
            const TapeValue swap = *a;
            *a = *b;
            *b = swap;
            const uint32_t c = ca;
            ca = cb;
            cb = c;
            token = tape_token_swapped[token];
        }
        // A pointer and an integer other than a null pointer constant are looked at further (#3820), where the code below
        // already tells them apart: an integer on the left, here; a constant or a variable on the right, where its
        // compare is made (#4216). (Not pointers of distinct types: narrower, that test cost sqlite3.c's compile more
        // than its unit's worth, 37.6 K instructions with it.)
        // Pointers of distinct types (-Wcompare-distinct-pointer-types, #4331): a type handle compare first, the cold check
        // only where they differ.
        if (__builtin_expect(ca == TAPE_CLASS_PTR && cb == TAPE_CLASS_PTR && a->type != b->type, 0))
        {
            tape_cc_pointer_compare_check(cc, token, a, b, ca, cb);
        }
        if (ca != TAPE_CLASS_PTR)
        {
            tape_cc_pointer_compare_check(cc, token, a, b, ca, cb);
            tape_cc_convert(cc, a, ca, BUSTER_TAPE_T_ULONG);
            ca = TAPE_CLASS_U64;
        }
        if (cb != TAPE_CLASS_PTR && cb != TAPE_CLASS_U64 && cb != TAPE_CLASS_I64)
        {
            tape_cc_convert(cc, b, cb, BUSTER_TAPE_T_ULONG);
            cb = TAPE_CLASS_U64;
        }
        tape_cc_ready(cc, a);
        if (a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM)
        {
            const TapeConst r = tape_const_binary(token, (TapeConst){ .value = a->imm, .is_unsigned = 1, .is_wide = 1 }, (TapeConst){ .value = b->imm, .is_unsigned = 1, .is_wide = 1 });
            a->imm = r.value;
            a->type = BUSTER_TAPE_T_INT;
        }
        else
        {
            if (b->kind == TAPE_VALUE_IMM && b->imm == (int64_t)(int32_t)b->imm)
            {
                if (((BUSTER_TAPE_KINDS_MEMORY >> a->kind) & 1u) != 0)
                {
                    if (__builtin_expect(b->imm != 0, 0) && cb != TAPE_CLASS_PTR)
                    {
                        tape_cc_pointer_compare_check(cc, token, a, b, ca, cb);
                    }
                    tape_x_alu_mi(cc, TAPE_ALU_CMP, a, (int32_t)b->imm, 8);
                }
                else
                {
                    tape_cc_to_reg(cc, a, ca);
                    if (b->imm == 0)
                    {
                        tape_x_rr(cc, 0x85 | BUSTER_TAPE_X_W, a->reg, a->reg);
                    }
                    else
                    {
                        if (cb != TAPE_CLASS_PTR)
                        {
                            tape_cc_pointer_compare_check(cc, token, a, b, ca, cb);
                        }
                        tape_x_alu_ri(cc, TAPE_ALU_CMP, a->reg, (int32_t)b->imm, true);
                    }
                }
            }
            else
            {
                // An integer here, a variable or a constant past 32 bits, is no null pointer constant (#4216).
                if (__builtin_expect(cb != TAPE_CLASS_PTR, 0))
                {
                    tape_cc_pointer_compare_check(cc, token, a, b, ca, cb);
                }
                tape_cc_to_reg(cc, a, ca);
                tape_cc_ready(cc, b);
                if (((BUSTER_TAPE_KINDS_MEMORY >> b->kind) & 1u) != 0)
                {
                    tape_x_rm(cc, 0x3b | BUSTER_TAPE_X_W, a->reg, b, 0);
                }
                else
                {
                    tape_cc_to_reg(cc, b, cb);
                    tape_x_rr(cc, 0x39 | BUSTER_TAPE_X_W, b->reg, a->reg);
                }
                tape_cc_release(cc, b);
            }
            tape_cc_release(cc, a);
            cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
            a->kind = TAPE_VALUE_FLAGS;
            a->reg = tape_cc_of_token[token][1];
            a->index = 0;
            a->flags = 0;
            a->imm = 0;
            a->type = BUSTER_TAPE_T_INT;
        }
    }
    else
    {
        tape_cc_bail(cc, "an operator that pointer operands don't have");
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// 128-bit integers. One is an object of 16 bytes in memory, or a 64-bit value in a register or a constant that
// stands for its extension. Sums, products, the bitwise operators and shifts by a constant are made; the rest
// leaves the path.

// The high half of a 128-bit value held as a register or a constant is known zero.
static inline bool tape_cc_wide_high_zero(const TapeValue* v)
{
    return (v->kind == TAPE_VALUE_REG && (v->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) == 0) ||
           (v->kind == TAPE_VALUE_IMM && (v->flags & BUSTER_TAPE_VALUE_WIDE_POOL) == 0 && ((v->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) == 0 || v->imm >= 0));
}

// A 128-bit value written to the 16 bytes at `target` (LOCAL, GLOBAL or IND). The value's registers are released.
static void tape_cc_wide_write(TapeCC* cc, TapeValue* target, TapeValue* v)
{
    TapeValue high = *target;
    high.disp += 8;
    tape_cc_ready(cc, v);
    if (v->kind == TAPE_VALUE_IMM)
    {
        // Each half by an immediate where 32 signed bits hold it, else through r11.
        uint64_t halves[2] = { 0, 0 };
        tape_cc_wide_halves(cc, v, halves, halves + 1);
        for (uint32_t i = 0; i < 2u; i += 1)
        {
            TapeValue* const place = i == 0 ? target : &high;
            const int64_t half = (int64_t)halves[i];
            if (half == (int64_t)(int32_t)half)
            {
                tape_x_mov_mi(cc, place, (int32_t)half, 8);
            }
            else
            {
                tape_x_mov_ri(cc, TAPE_R11, half, true);
                tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, place, 0);
            }
        }
    }
    else if (v->kind == TAPE_VALUE_REG)
    {
        tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, v->reg, target, 0);
        if ((v->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) != 0)
        {
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, v->reg);
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 7, TAPE_R11);
            tape_x_imm8(cc, 63);
            tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, &high, 0);
        }
        else
        {
            tape_x_mov_mi(cc, &high, 0, 8);
        }
        cc->gp_free |= 1u << v->reg;
    }
    else if (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
    {
        tape_cc_copy_record(cc, target, v, 16);
        tape_cc_release(cc, v);
    }
    else
    {
        tape_cc_bail(cc, "a 128-bit value the path can't store");
    }
}

// A 128-bit value as 16 bytes in memory: a temporary of the frame where it was a register or a constant.
static void tape_cc_wide_to_memory(TapeCC* cc, TapeValue* v)
{
    tape_cc_ready(cc, v);
    if (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) == 0)
    {
        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
        TapeValue target = { .type = v->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        tape_cc_wide_write(cc, &target, v);
        *v = target;
    }
}

static __attribute__((noinline)) void tape_cc_convert_wide(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    const bool from_wide = tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128);
    const bool to_wide = tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128);
    const uint32_t floating = BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80);
    if (__builtin_expect(from == TAPE_CLASS_BITINT || to == TAPE_CLASS_BITINT, 0))
    {
        // _BitInt's own (c_tape_bitint.c).
        tape_cc_convert_bitint(cc, v, from, to, to_type);
    }
    else if (__builtin_expect(tape_class_in(from, BUSTER_TAPE_CLASSES_COMPLEX) || tape_class_in(to, BUSTER_TAPE_CLASSES_COMPLEX), 0))
    {
        tape_cc_convert_complex(cc, v, from, to, to_type);
    }
    else if (__builtin_expect(from == TAPE_CLASS_F128 || to == TAPE_CLASS_F128, 0))
    {
        // __float128's own (c_tape_f128.c).
        tape_cc_convert_f128(cc, v, from, to, to_type);
    }
    else if (__builtin_expect((from_wide && tape_class_in(to, floating)) || (to_wide && tape_class_in(from, floating)), 0))
    {
        // Between a 128-bit integer and a floating type: libgcc's helpers (c_tape_i128.c).
        tape_cc_wide_convert_float(cc, v, from, to, to_type);
    }
    else if (from == TAPE_CLASS_F80 || to == TAPE_CLASS_F80)
    {
        // A long double's conversions are their own (c_tape_f80.c); they come this way so that tape_cc_convert,
        // which is everywhere, is one test and one call.
        tape_cc_convert_f80(cc, v, from, to, to_type);
    }
    else if (from_wide && to_wide)
    {
        v->type = to_type;
    }
    else if (to_wide)
    {
        if (!tape_class_in(from, BUSTER_TAPE_CLASSES_GP))
        {
            tape_cc_bail(cc, "a conversion of a floating value to a 128-bit integer");
        }
        else
        {
            // The value as 64 bits, which stand for their extension.
            const bool is_signed = tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED);
            if (v->kind != TAPE_VALUE_IMM)
            {
                if (tape_class_sizes[from] < 8u || v->kind == TAPE_VALUE_FLAGS)
                {
                    (void)tape_cc_convert_narrow(cc, v, from, is_signed ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG);
                }
                tape_cc_to_reg(cc, v, TAPE_CLASS_I64);
            }
            v->flags = (uint8_t)(is_signed ? BUSTER_TAPE_VALUE_WIDE_SIGNED : 0);
            v->type = to_type;
        }
    }
    else if (tape_class_in(to, BUSTER_TAPE_CLASSES_GP) && to != TAPE_CLASS_BOOL)
    {
        // The low bytes.
        if (v->kind == TAPE_VALUE_IMM)
        {
            uint64_t low = 0;
            uint64_t high = 0;
            tape_cc_wide_halves(cc, v, &low, &high);
            v->flags = 0;
            v->imm = tape_imm_normalize(to, (int64_t)low);
            v->type = to_type;
        }
        else if (v->kind == TAPE_VALUE_REG)
        {
            v->flags = 0;
            v->type = BUSTER_TAPE_T_ULONG;
            (void)tape_cc_convert_narrow(cc, v, TAPE_CLASS_U64, to_type);
        }
        else
        {
            v->type = to_type;
        }
    }
    else if (to == TAPE_CLASS_BOOL)
    {
        // Its truth: a constant's at once (its 64 bits stand for their extension), else the condition's flags.
        if (v->kind == TAPE_VALUE_IMM)
        {
            v->imm = v->imm != 0;
            v->flags = 0;
        }
        else
        {
            tape_cc_to_flags(cc, v, from);
        }
        v->type = to_type;
    }
    else
    {
        tape_cc_bail(cc, "a conversion of a 128-bit integer the path doesn't make");
    }
}

// A 128-bit value, not a constant, as the condition "it isn't zero" (tape_cc_to_flags', by way of
// tape_cc_f80_to_flags, #3820): a register's 64 bits, which stand for their extension, tested; else the halves or'd.
static __attribute__((noinline)) void tape_cc_wide_to_flags(TapeCC* cc, TapeValue* v)
{
    tape_cc_ready(cc, v);
    if (v->kind == TAPE_VALUE_REG)
    {
        tape_x_rr(cc, 0x85 | BUSTER_TAPE_X_W, v->reg, v->reg);
        cc->gp_free |= 1u << v->reg;
    }
    else
    {
        tape_cc_wide_to_memory(cc, v);
        tape_cc_ready(cc, v);
        TapeValue high = *v;
        high.disp += 8;
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, v, 0);
        tape_x_rm(cc, 0x0b | BUSTER_TAPE_X_W, TAPE_R11, &high, 0);
        tape_cc_release(cc, v);
    }
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
    v->kind = TAPE_VALUE_FLAGS;
    v->reg = TAPE_CC_NE;
    v->index = 0;
    v->flags = 0;
    v->imm = 0;
    v->type = BUSTER_TAPE_T_INT;
}

// A half of a 128-bit operand into `reg`: a constant's by a move that keeps the flags, an object's by a load.
static void tape_cc_wide_half_load(TapeCC* cc, uint32_t reg, const TapeValue* v, bool high)
{
    if (v->kind == TAPE_VALUE_IMM)
    {
        uint64_t halves[2] = { 0, 0 };
        tape_cc_wide_halves(cc, v, halves, halves + 1);
        tape_x_mov_ri(cc, reg, (int64_t)halves[high ? 1 : 0], true);
    }
    else
    {
        TapeValue half = *v;
        half.disp += high ? 8 : 0;
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, reg, &half, 0);
    }
}

// op reg, a half of a 128-bit operand: a constant's as an immediate (the caller's: one whose halves 32 signed bits
// hold), an object's from memory. `alu` is the operation's number (TAPE_ALU_*, 3 sbb).
static void tape_cc_wide_half_op(TapeCC* cc, uint32_t alu, uint32_t reg, const TapeValue* v, bool high)
{
    if (v->kind == TAPE_VALUE_IMM)
    {
        uint64_t halves[2] = { 0, 0 };
        tape_cc_wide_halves(cc, v, halves, halves + 1);
        tape_x_alu_ri(cc, alu, reg, (int32_t)halves[high ? 1 : 0], true);
    }
    else
    {
        TapeValue half = *v;
        half.disp += high ? 8 : 0;
        tape_x_rm(cc, ((alu << 3) | 3u) | BUSTER_TAPE_X_W, reg, &half, 0);
    }
}

// A comparison of an operand of the integer class `operand` (narrower than 128 bits: a 128-bit comparison converted
// it) with a 128-bit constant its type's range doesn't hold, in the comparison's class `cls` (#3820): clang's
// -Wtautological-constant-out-of-range-compare, quiet where it isn't evaluated, as tape_cc_compare_questioned has it
// for the narrower comparisons. In an unsigned comparison a signed operand's values wrap to two runs with a hole
// between, where a constant makes only == and != constant.
static __attribute__((noinline, cold)) void tape_cc_compare_wide_range(TapeCC* cc, uint32_t token, uint32_t operand, const TapeValue* constant, uint32_t cls)
{
    uint64_t low = 0;
    uint64_t high = 0;
    tape_cc_wide_halves(cc, constant, &low, &high);
    const uint32_t width = operand == TAPE_CLASS_BOOL ? 1u : tape_class_sizes[operand] * 8u;
    const bool operand_signed = tape_class_in(operand, BUSTER_TAPE_CLASSES_SIGNED);
    // The operand's range: [least, most] (least <= 0 <= most).
    const uint64_t most = operand_signed ? (UINT64_C(1) << (width - 1u)) - 1u : (width == 64u ? UINT64_MAX : (UINT64_C(1) << width) - 1u);
    const int64_t least = operand_signed ? (int64_t)(UINT64_C(0) - (UINT64_C(1) << (width - 1u))) : 0;
    // Past the top: the constant non-negative (in the comparison's signedness) and more than `most`.
    const bool negative = cls == TAPE_CLASS_I128 && (int64_t)high < 0;
    const bool above = !negative && (high != 0 || low > most);
    // Below the bottom (a signed comparison's negative constant): past -2^64, or below `least`.
    const bool below = negative && (high != UINT64_MAX || (int64_t)low >= 0 || (int64_t)low < least);
    bool out = above || below;
    if (cls == TAPE_CLASS_U128 && operand_signed)
    {
        // The hole: above `most` and below the negative values' run (2^128 + least and up).
        const bool hole = above && !(high == UINT64_MAX && low >= (uint64_t)least);
        out = hole && (token == TAPE_EQ || token == TAPE_NE);
    }
    if (out && tape_cc_evaluated(cc))
    {
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_TAUTOLOGICAL_OUT_OF_RANGE_COMPARE, "a comparison with a constant the operand's type doesn't hold (-Wtautological-constant-out-of-range-compare)");
    }
}

// A comparison of 128-bit integers, the operands converted to their common class `cls` (#3820) from `ca` and `cb`.
// Two constants are compared here. Else == and != test the halves' differences or'd, and the others the flags of a
// 128-bit subtraction (cmp of the low halves, sbb of the high ones), whose carry and sign answer < and >=: > and <=
// subtract the other way. A constant is an immediate where 32 signed bits hold both its halves.
static void tape_cc_compare_wide(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb, uint32_t cls)
{
    const bool is_signed = cls == TAPE_CLASS_I128;
    if (a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM)
    {
        uint64_t a_low = 0;
        uint64_t a_high = 0;
        uint64_t b_low = 0;
        uint64_t b_high = 0;
        tape_cc_wide_halves(cc, a, &a_low, &a_high);
        tape_cc_wide_halves(cc, b, &b_low, &b_high);
        // The high halves compared as the class's, the low ones unsigned.
        const int32_t highs = is_signed ? ((int64_t)a_high > (int64_t)b_high) - ((int64_t)a_high < (int64_t)b_high) : (a_high > b_high) - (a_high < b_high);
        const int32_t order = highs != 0 ? highs : (a_low > b_low) - (a_low < b_low);
        const bool truth = token == TAPE_LT ? order < 0 : token == TAPE_GT ? order > 0 : token == TAPE_LE ? order <= 0 : token == TAPE_GE ? order >= 0 : token == TAPE_EQ ? order == 0 : order != 0;
        a->imm = truth;
        a->flags = 0;
    }
    else
    {
        // An operand narrower than 128 bits against a constant its type's range doesn't hold.
        if (b->kind == TAPE_VALUE_IMM && tape_class_in(ca, BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_compare_wide_range(cc, token, ca, b, cls);
        }
        else if (a->kind == TAPE_VALUE_IMM && tape_class_in(cb, BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_compare_wide_range(cc, token, cb, a, cls);
        }
        // The constant, if there is one, on the right; then x - y's flags, x the left operand but for > and <=.
        if (a->kind == TAPE_VALUE_IMM)
        {
            const TapeValue swap = *a;
            *a = *b;
            *b = swap;
            token = tape_token_swapped[token];
        }
        const bool reverse = token == TAPE_GT || token == TAPE_LE;
        TapeValue* const x = reverse ? b : a;
        TapeValue* const y = reverse ? a : b;
        const uint32_t condition = tape_cc_of_token[reverse ? tape_token_swapped[token] : token][!is_signed];
        uint64_t y_low = 0;
        uint64_t y_high = 0;
        if (y->kind == TAPE_VALUE_IMM)
        {
            tape_cc_wide_halves(cc, y, &y_low, &y_high);
        }
        if (x->kind != TAPE_VALUE_IMM)
        {
            tape_cc_wide_to_memory(cc, x);
        }
        if (y->kind != TAPE_VALUE_IMM || (int64_t)y_low != (int64_t)(int32_t)y_low || (int64_t)y_high != (int64_t)(int32_t)y_high)
        {
            tape_cc_wide_to_memory(cc, y);
        }
        if (token == TAPE_EQ || token == TAPE_NE)
        {
            const uint32_t low = tape_cc_gp_alloc(cc);
            tape_cc_ready(cc, x);
            tape_cc_ready(cc, y);
            tape_cc_wide_half_load(cc, low, x, false);
            tape_cc_wide_half_op(cc, TAPE_ALU_XOR, low, y, false);
            tape_cc_wide_half_load(cc, TAPE_R11, x, true);
            tape_cc_wide_half_op(cc, TAPE_ALU_XOR, TAPE_R11, y, true);
            tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, TAPE_R11, low);
            cc->gp_free |= 1u << low;
        }
        else
        {
            tape_cc_ready(cc, x);
            tape_cc_ready(cc, y);
            tape_cc_wide_half_load(cc, TAPE_R11, x, false);
            tape_cc_wide_half_op(cc, TAPE_ALU_CMP, TAPE_R11, y, false);
            tape_cc_wide_half_load(cc, TAPE_R11, x, true);
            tape_cc_wide_half_op(cc, 3u, TAPE_R11, y, true);
        }
        if (x->kind != TAPE_VALUE_IMM)
        {
            tape_cc_release(cc, x);
        }
        if (y->kind != TAPE_VALUE_IMM)
        {
            tape_cc_release(cc, y);
        }
        a->kind = TAPE_VALUE_FLAGS;
        a->reg = (uint8_t)condition;
        a->index = 0;
        a->flags = 0;
        a->imm = 0;
    }
    a->type = BUSTER_TAPE_T_INT;
}

// An operation of two 128-bit constants (a shift's count is 0 to 127), made here with clang's questions of it
// (#3820), as tape_const_questioned asks them of narrower ones: signed arithmetic that overflows
// (-Winteger-overflow, where it is evaluated), a left shift of a negative signed value (-Wshift-negative-value, at
// run time's places) and a signed left shift whose result needs more bits than 128 and a sign (-Wshift-overflow).
static __attribute__((noinline)) void tape_cc_wide_fold(TapeCC* cc, uint32_t token, TapeValue* a, const TapeValue* b, uint32_t cls, uint32_t type)
{
    typedef unsigned __int128 TapeU128;
    uint64_t a_low = 0;
    uint64_t a_high = 0;
    uint64_t b_low = (uint64_t)b->imm;
    uint64_t b_high = 0;
    tape_cc_wide_halves(cc, a, &a_low, &a_high);
    if (token != TAPE_SHL && token != TAPE_SHR)
    {
        tape_cc_wide_halves(cc, b, &b_low, &b_high);
    }
    const TapeU128 x = ((TapeU128)a_high << 64) | a_low;
    const TapeU128 y = ((TapeU128)b_high << 64) | b_low;
    const bool is_signed = cls == TAPE_CLASS_I128;
    const uint32_t n = (uint32_t)(b_low & 127u);
    __int128 signed_result = 0;
    TapeU128 r = 0;
    uint32_t questioned = BUSTER_TAPE_QUESTION_NONE;
    switch (token)
    {
        case TAPE_PLUS:
            r = x + y;
            questioned = is_signed && __builtin_add_overflow((__int128)x, (__int128)y, &signed_result) ? BUSTER_TAPE_QUESTION_EVALUATED : questioned;
            break;
        case TAPE_MINUS:
            r = x - y;
            questioned = is_signed && __builtin_sub_overflow((__int128)x, (__int128)y, &signed_result) ? BUSTER_TAPE_QUESTION_EVALUATED : questioned;
            break;
        case TAPE_STAR:
            r = x * y;
            questioned = is_signed && __builtin_mul_overflow((__int128)x, (__int128)y, &signed_result) ? BUSTER_TAPE_QUESTION_EVALUATED : questioned;
            break;
        case TAPE_SLASH:
        case TAPE_PERCENT:
        {
            // A zero divisor is -Wdivision-by-zero's; the signed quotient of the least value by -1 overflows.
            const bool zero = y == 0;
            const bool overflow = is_signed && x == ((TapeU128)1 << 127) && y == ~(TapeU128)0;
            questioned = zero ? BUSTER_TAPE_QUESTION_ALWAYS : (overflow ? BUSTER_TAPE_QUESTION_EVALUATED : questioned);
            if (!zero && !overflow)
            {
                const TapeU128 q = is_signed ? (TapeU128)((__int128)x / (__int128)y) : x / y;
                r = token == TAPE_SLASH ? q : x - q * y;
            }
            break;
        }
        case TAPE_AMP: r = x & y; break;
        case TAPE_PIPE: r = x | y; break;
        case TAPE_CARET: r = x ^ y; break;
        case TAPE_SHL:
        {
            r = x << n;
            // The left operand's significant bits as a signed value, the sign's among them (1 for 0).
            const uint32_t zeros = a_high != 0 ? (uint32_t)__builtin_clzll(a_high) : 64u + (a_low != 0 ? (uint32_t)__builtin_clzll(a_low) : 64u);
            const uint32_t bits = 129u - zeros;
            questioned = !is_signed ? questioned : ((int64_t)a_high < 0 ? BUSTER_TAPE_QUESTION_RUNTIME : (n + bits > 129u ? BUSTER_TAPE_QUESTION_ALWAYS : questioned));
            break;
        }
        default:
            r = is_signed ? (TapeU128)((__int128)x >> n) : x >> n;
            break;
    }
    if (__builtin_expect(questioned != BUSTER_TAPE_QUESTION_NONE, 0) &&
        (questioned == BUSTER_TAPE_QUESTION_ALWAYS || (questioned == BUSTER_TAPE_QUESTION_EVALUATED ? BUSTER_TAPE_LIVE(cc) : tape_cc_diagnosed(cc))))
    {
        tape_cc_bail(cc, "a constant operation the full pipeline questions (a shift, a division by zero, an overflow)");
    }
    tape_cc_wide_constant(cc, a, (uint64_t)r, (uint64_t)(r >> 64));
    a->type = type;
}

static __attribute__((noinline)) void tape_cc_binary_wide(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb)
{
    const bool shift = token == TAPE_SHL || token == TAPE_SHR;
    const uint32_t cls = shift ? ca : (ca == TAPE_CLASS_U128 || cb == TAPE_CLASS_U128 ? (uint32_t)TAPE_CLASS_U128 : (uint32_t)TAPE_CLASS_I128);
    const uint32_t type = cls == TAPE_CLASS_U128 ? BUSTER_TAPE_T_UINT128 : BUSTER_TAPE_T_INT128;
    if (shift)
    {
        const bool constant = b->kind == TAPE_VALUE_IMM;
        const bool wide_left = tape_class_in(ca, BUSTER_TAPE_CLASSES_WIDE128);
        const bool wide_right = tape_class_in(cb, BUSTER_TAPE_CLASSES_WIDE128);
        uint64_t count_low = 0;
        uint64_t count_high = 0;
        if (constant && wide_right)
        {
            tape_cc_wide_halves(cc, b, &count_low, &count_high);
        }
        const bool count_in_range = !wide_right || (count_high == 0 && count_low <= 127u);
        if (!tape_class_in(cb, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) ||
            (!wide_left && !tape_class_in(ca, BUSTER_TAPE_CLASSES_INTEGER)) ||
            (wide_left && constant && (!count_in_range || b->imm < 0 || b->imm > 127)) ||
            (!wide_left && constant && !count_in_range && tape_cc_diagnosed(cc)))
        {
            tape_cc_bail(cc, "a shift of a narrower integer by a constant 128-bit count, or of a 128-bit one by a constant past its width");
        }
        else if (!wide_left)
        {
            // A narrower integer by a 128-bit count (#4246): the promoted left operand's shift, the count's low
            // half in rcx as tape_cc_binary_special's variable shift takes it, a constant count's low bits as its
            // immediate (a constant past its width or negative the full pipeline questions leaves above).
            const uint32_t promoted = tape_class_promote(ca);
            if (constant)
            {
                TapeValue count = *b;
                count.flags = 0;
                count.imm = wide_right ? (int64_t)(count_in_range ? count_low : count_low & (promoted == TAPE_CLASS_I64 || promoted == TAPE_CLASS_U64 ? 63u : 31u)) : b->imm;
                tape_cc_binary_special(cc, token, a, &count, ca, promoted, promoted);
            }
            else
            {
                tape_cc_gp_evict(cc, TAPE_RCX);
                tape_cc_gp_take(cc, TAPE_RCX);
                tape_cc_wide_to_memory(cc, b);
                tape_cc_ready(cc, b);
                tape_cc_wide_half_load(cc, TAPE_RCX, b, false);
                tape_cc_release(cc, b);
                TapeValue count = { .type = BUSTER_TAPE_T_UINT, .kind = TAPE_VALUE_REG, .reg = TAPE_RCX };
                tape_cc_binary_special(cc, token, a, &count, ca, TAPE_CLASS_U32, promoted);
            }
            a->type = tape_arithmetic_type(promoted, a->type, BUSTER_TAPE_T_VOID);
            b->kind = TAPE_VALUE_VOID;
        }
        else if (!constant)
        {
            tape_cc_wide_shift_variable(cc, token, a, b, ca, cb);
        }
        else if (a->kind == TAPE_VALUE_IMM)
        {
            if (wide_right)
            {
                b->imm = (int64_t)count_low;
                b->flags = (uint8_t)(b->flags & ~(BUSTER_TAPE_VALUE_WIDE_POOL | BUSTER_TAPE_VALUE_WIDE_SIGNED));
            }
            tape_cc_wide_fold(cc, token, a, b, ca, type);
        }
        else
        {
            if (wide_right)
            {
                b->imm = (int64_t)count_low;
                b->flags = (uint8_t)(b->flags & ~(BUSTER_TAPE_VALUE_WIDE_POOL | BUSTER_TAPE_VALUE_WIDE_SIGNED));
            }
            const uint32_t n = (uint32_t)b->imm;
            const bool arithmetic = token == TAPE_SHR && ca == TAPE_CLASS_I128;
            tape_cc_wide_to_memory(cc, a);
            const uint32_t low = tape_cc_gp_alloc(cc);
            tape_cc_ready(cc, a);
            TapeValue high_half = *a;
            high_half.disp += 8;
            tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, low, a, 0);
            tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, &high_half, 0);
            tape_cc_release(cc, a);
            if (token == TAPE_SHR)
            {
                if (n >= 64u)
                {
                    tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, low, TAPE_R11);
                    if (n > 64u)
                    {
                        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, arithmetic ? 7u : 5u, low);
                        tape_x_imm8(cc, (int32_t)(n - 64u));
                    }
                    if (arithmetic)
                    {
                        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 7, TAPE_R11);
                        tape_x_imm8(cc, 63);
                    }
                    else
                    {
                        tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
                    }
                }
                else if (n != 0)
                {
                    // shrd low, high, n; then the high half's own shift.
                    tape_x_rr(cc, 0xac | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, low);
                    tape_x_imm8(cc, (int32_t)n);
                    tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, arithmetic ? 7u : 5u, TAPE_R11);
                    tape_x_imm8(cc, (int32_t)n);
                }
            }
            else if (n >= 64u)
            {
                tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, low);
                if (n > 64u)
                {
                    tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, TAPE_R11);
                    tape_x_imm8(cc, (int32_t)(n - 64u));
                }
                tape_x_rr(cc, 0x31, low, low);
            }
            else if (n != 0)
            {
                // shld high, low, n; then the low half's own shift.
                tape_x_rr(cc, 0xa4 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, low, TAPE_R11);
                tape_x_imm8(cc, (int32_t)n);
                tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, low);
                tape_x_imm8(cc, (int32_t)n);
            }
            const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, low, TAPE_RBP, slot);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot + 8);
            cc->gp_free |= 1u << low;
            *a = (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        }
    }
    else if (token >= TAPE_LT && token <= TAPE_NE && (tape_class_in(ca, BUSTER_TAPE_CLASSES_INTEGER) || tape_class_in(ca, BUSTER_TAPE_CLASSES_WIDE128)) &&
             (tape_class_in(cb, BUSTER_TAPE_CLASSES_INTEGER) || tape_class_in(cb, BUSTER_TAPE_CLASSES_WIDE128)))
    {
        if (!tape_class_in(ca, BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_convert_wide(cc, a, ca, cls, type);
        }
        if (!tape_class_in(cb, BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_convert_wide(cc, b, cb, cls, type);
        }
        tape_cc_compare_wide(cc, token, a, b, ca, cb, cls);
    }
    else if ((token == TAPE_SLASH || token == TAPE_PERCENT) && tape_class_in(ca, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) &&
             tape_class_in(cb, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
    {
        // A division or a remainder: folded where both are constants, else libgcc's helper's call (c_tape_i128.c).
        if (b->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, b);
        }
        if (a->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, a);
        }
        tape_cc_convert_wide(cc, a, ca, cls, type);
        tape_cc_convert_wide(cc, b, cb, cls, type);
        if (a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM)
        {
            tape_cc_wide_fold(cc, token, a, b, cls, type);
        }
        else
        {
            tape_cc_wide_divide(cc, token, a, b, cls, type);
        }
    }
    else if (!(token == TAPE_STAR || token == TAPE_PLUS || token == TAPE_MINUS || token == TAPE_AMP || token == TAPE_CARET || token == TAPE_PIPE) ||
             !(tape_class_in(ca, BUSTER_TAPE_CLASSES_GP) || tape_class_in(ca, BUSTER_TAPE_CLASSES_WIDE128)) || !(tape_class_in(cb, BUSTER_TAPE_CLASSES_GP) || tape_class_in(cb, BUSTER_TAPE_CLASSES_WIDE128)))
    {
        tape_cc_bail(cc, "an operator on 128-bit integers that the path doesn't make");
    }
    else
    {
        if (!tape_class_in(ca, BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_convert_wide(cc, a, ca, cls, type);
        }
        if (!tape_class_in(cb, BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_convert_wide(cc, b, cb, cls, type);
        }
        if (a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM)
        {
            tape_cc_wide_fold(cc, token, a, b, cls, type);
        }
        else if (token == TAPE_STAR)
        {
            // The halves' products: low by low in full, the cross terms' low halves added to its high half.
            const bool no_cross = tape_cc_wide_high_zero(a) && tape_cc_wide_high_zero(b);
            tape_cc_wide_to_memory(cc, a);
            tape_cc_wide_to_memory(cc, b);
            // rax and rdx are the multiplication's, each taken as it is evicted: what the second eviction or an
            // operand's reload moves must go to neither (a remainder waiting in rdx went to rax, free a moment before).
            tape_cc_gp_evict(cc, TAPE_RAX);
            tape_cc_gp_take(cc, TAPE_RAX);
            tape_cc_gp_evict(cc, TAPE_RDX);
            tape_cc_gp_take(cc, TAPE_RDX);
            tape_cc_ready(cc, a);
            tape_cc_ready(cc, b);
            TapeValue a_high = *a;
            TapeValue b_high = *b;
            a_high.disp += 8;
            b_high.disp += 8;
            tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, a, 0);
            tape_x_rm(cc, 0xf7 | BUSTER_TAPE_X_W, 4, b, 0);
            if (!no_cross)
            {
                tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, &a_high, 0);
                tape_x_rm(cc, 0xaf | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, b, 0);
                tape_x_rr(cc, 0x01 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RDX);
                tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, a, 0);
                tape_x_rm(cc, 0xaf | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, &b_high, 0);
                tape_x_rr(cc, 0x01 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RDX);
            }
            tape_cc_release(cc, a);
            tape_cc_release(cc, b);
            const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, slot);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_RBP, slot + 8);
            cc->gp_free |= (1u << TAPE_RAX) | (1u << TAPE_RDX);
            *a = (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        }
        else
        {
            // A copy of the left operand in a temporary, the right one applied to it half by half.
            const uint32_t low_op = tape_alu_of_token[token];
            const uint32_t high_op = token == TAPE_PLUS ? 2u : (token == TAPE_MINUS ? 3u : low_op);
            const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
            TapeValue target = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
            TapeValue target_high = target;
            target_high.disp += 8;
            tape_cc_wide_write(cc, &target, a);
            if ((b->flags & BUSTER_TAPE_VALUE_WIDE_POOL) != 0 && b->kind == TAPE_VALUE_IMM)
            {
                // A constant past 64 bits as an object.
                tape_cc_wide_to_memory(cc, b);
            }
            tape_cc_ready(cc, b);
            if (b->kind == TAPE_VALUE_IMM)
            {
                tape_x_mov_ri(cc, TAPE_R11, b->imm, true);
                tape_x_rm(cc, ((low_op << 3) | 1u) | BUSTER_TAPE_X_W, TAPE_R11, &target, 0);
                tape_x_alu_mi(cc, high_op, &target_high, (b->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) != 0 && b->imm < 0 ? -1 : 0, 8);
            }
            else if (b->kind == TAPE_VALUE_REG)
            {
                if ((b->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) != 0)
                {
                    // The high half is the sign's copies, made in r11 first (the shift sets the flags), then the low
                    // halves' operation and the high ones' with its carry (#3820).
                    tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, b->reg);
                    tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 7, TAPE_R11);
                    tape_x_imm8(cc, 63);
                    tape_x_rm(cc, ((low_op << 3) | 1u) | BUSTER_TAPE_X_W, b->reg, &target, 0);
                    tape_x_rm(cc, ((high_op << 3) | 1u) | BUSTER_TAPE_X_W, TAPE_R11, &target_high, 0);
                }
                else
                {
                    tape_x_rm(cc, ((low_op << 3) | 1u) | BUSTER_TAPE_X_W, b->reg, &target, 0);
                    tape_x_alu_mi(cc, high_op, &target_high, 0, 8);
                }
                cc->gp_free |= 1u << b->reg;
            }
            else
            {
                TapeValue b_high = *b;
                b_high.disp += 8;
                tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, b, 0);
                tape_x_rm(cc, ((low_op << 3) | 1u) | BUSTER_TAPE_X_W, TAPE_R11, &target, 0);
                tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, &b_high, 0);
                tape_x_rm(cc, ((high_op << 3) | 1u) | BUSTER_TAPE_X_W, TAPE_R11, &target_high, 0);
                tape_cc_release(cc, b);
            }
            *a = target;
        }
    }
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
}

// The value range of each integer class, for a comparison's operand of that type (a bit-field's: its declared type's).
static const int64_t tape_class_low[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_I8] = -128, [TAPE_CLASS_I16] = -32768, [TAPE_CLASS_I32] = INT32_MIN, [TAPE_CLASS_I64] = INT64_MIN,
};
static const int64_t tape_class_high[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_I8] = 127, [TAPE_CLASS_U8] = 255, [TAPE_CLASS_I16] = 32767, [TAPE_CLASS_U16] = 65535, [TAPE_CLASS_I32] = INT32_MAX,
    [TAPE_CLASS_U32] = UINT32_MAX, [TAPE_CLASS_I64] = INT64_MAX, [TAPE_CLASS_BOOL] = 1,
};

static __attribute__((noinline, cold)) void tape_cc_compare_questioned(TapeCC* cc, uint32_t token, const TapeValue* other, const TapeValue* constant);

// a = a op b for a binary operator that isn't && or ||. Both values have decayed; b is consumed.
// An == or != of an array's or a function's designator with a null pointer constant (-Wtautological-pointer-compare,
// #3820): the operands not yet decayed, `ca` and `cb` their classes. On the decay's rare path alone.
static __attribute__((noinline, cold)) void tape_cc_binary_designators(TapeCC* cc, uint32_t token, const TapeValue* a, const TapeValue* b, uint32_t ca, uint32_t cb)
{
    const bool equality = token == TAPE_EQ || token == TAPE_NE;
    const bool a_null = a->kind == TAPE_VALUE_IMM && a->imm == 0;
    const bool b_null = b->kind == TAPE_VALUE_IMM && b->imm == 0;
    const bool a_designator = (ca == TAPE_CLASS_ARRAY || ca == TAPE_CLASS_FUNCTION) && tape_cc_designator_known(cc, a);
    const bool b_designator = (cb == TAPE_CLASS_ARRAY || cb == TAPE_CLASS_FUNCTION) && tape_cc_designator_known(cc, b);
    if (equality && ((a_designator && b_null) || (b_designator && a_null)))
    {
        tape_cc_bail_warning(cc, "an array or a function compared with null (-Wtautological-pointer-compare)");
    }
    // An array made a pointer by + or - whose result is that pointer (beside an integer): mark it on cc->last so
    // TAPE_OP_SIZEOF checks it once any enclosing parentheses close (-Wsizeof-array-decay, #4333). Subscripting or a
    // further binary operator clears cc->last, matching clang's warnOnSizeofOnArrayDecay.
    const uint32_t pointers = BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_ARRAY) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR);
    const bool a_decayed = ca == TAPE_CLASS_ARRAY && (token == TAPE_PLUS || token == TAPE_MINUS) && !tape_class_in(cb, pointers);
    const bool b_decayed = cb == TAPE_CLASS_ARRAY && token == TAPE_PLUS && !tape_class_in(ca, pointers);
    if ((a_decayed || b_decayed) && cc->unevaluated != 0)
    {
        cc->last |= BUSTER_TAPE_LAST_ARRAY_DECAY;
    }
}

// A binary operator's operands in a hint's operand (#4207), whose code isn't kept: a volatile object among them, which
// the operator reads in place where code is kept (#4196), is read there, an effect (tape_cc_volatile_read). Not in
// sizeof's operand.
static __attribute__((noinline, cold)) void tape_cc_hint_operands(TapeCC* cc, const TapeValue* a, const TapeValue* b)
{
    const bool a_object = (tape_cc_own_qualifiers(a->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0 && ((BUSTER_TAPE_KINDS_MEMORY >> a->kind) & 1u) != 0;
    const bool b_object = (tape_cc_own_qualifiers(b->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0 && ((BUSTER_TAPE_KINDS_MEMORY >> b->kind) & 1u) != 0;
    if ((a_object || b_object) && cc->unevaluated == 0)
    {
        tape_cc_hint_effect(cc);
    }
}

// A narrower integer shifted by a 128-bit count (#4246): clang and the full pipeline shift by the count's low
// 64 bits, and the result is the left operand promoted, not a 128-bit integer. A count known at run time is
// therefore made I64 or U64 in place (its low half: the load tape_cc_wide_shift_variable makes into cl), and
// the narrower operand's own variable shift takes it, its hardware masking (31 or 63) included. A constant
// 128-bit count is not made here: tape_cc_binary_wide leaves those, as it leaves a 128-bit left operand.
static __attribute__((noinline, cold)) void tape_cc_wide_shift_count(TapeCC* cc, uint32_t token, TapeValue* b, uint32_t ca, uint32_t* cb)
{
    if ((token == TAPE_SHL || token == TAPE_SHR) && tape_class_in(ca, BUSTER_TAPE_CLASSES_INTEGER) &&
        tape_class_in(*cb, BUSTER_TAPE_CLASSES_WIDE128) && b->kind != TAPE_VALUE_IMM)
    {
        const uint32_t to = *cb == TAPE_CLASS_U128 ? TAPE_CLASS_U64 : TAPE_CLASS_I64;
        tape_cc_convert_wide(cc, b, *cb, to, tape_class_types[to]);
        *cb = to;
    }
}

// A pointer and a 128-bit integer (#4205): added or subtracted, the integer is an index, which clang narrows to the
// pointer's 64 bits before it scales it, so the result is the pointer's arithmetic. The index's class is made I64 or
// U64 in place; any other operator is the pointer path's to refuse. Wider: an index past 64 bits (a pool constant).
static __attribute__((noinline, cold)) void tape_cc_wide_index(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t* ca, uint32_t* cb)
{
    const bool first = tape_class_in(*ca, BUSTER_TAPE_CLASSES_WIDE128);
    TapeValue* const index = first ? a : b;
    uint32_t* const cls = first ? ca : cb;
    if ((token == TAPE_PLUS || token == TAPE_MINUS) && tape_class_in(*cls, BUSTER_TAPE_CLASSES_WIDE128))
    {
        if (index->kind == TAPE_VALUE_IMM && (index->flags & BUSTER_TAPE_VALUE_WIDE_POOL) != 0)
        {
            tape_cc_bail(cc, "a pointer moved by a 128-bit constant past 64 bits");
        }
        const uint32_t to = *cls == TAPE_CLASS_U128 ? TAPE_CLASS_U64 : TAPE_CLASS_I64;
        tape_cc_convert_wide(cc, index, *cls, to, tape_class_types[to]);
        *cls = to;
    }
}

static void tape_cc_bitint_equality(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb);

static void tape_cc_binary(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b)
{
    // A condition with jumps waiting is made a value before any other code (the left one was when the operator came).
    if (__builtin_expect(b->kind == TAPE_VALUE_FLAGS, 0))
    {
        tape_cc_flags_to_reg(cc, b);
    }
    // (An operand clang folds from a const object's read makes the result one a conversion may question (#4584),
    // where the other operand folds too: a constant, or such a read or value. With a run-time operand, `flags | hidden`
    // of the compiler's link_program.c, clang folds nothing and says nothing, #4252.)
    const uint32_t a_folds = (uint32_t)BUSTER_TAPE_CONST_FOLDED(a) | (uint32_t)BUSTER_TAPE_CONST_DERIVED(a);
    const uint32_t b_folds = (uint32_t)BUSTER_TAPE_CONST_FOLDED(b) | (uint32_t)BUSTER_TAPE_CONST_DERIVED(b);
    const bool const_derived = ((a_folds | b_folds) & (a_folds | (uint32_t)(a->kind == TAPE_VALUE_IMM)) & (b_folds | (uint32_t)(b->kind == TAPE_VALUE_IMM))) != 0;
    // (Their values where the path knows both, which make the result's, #4252: tape_cc_fold_note below.)
    if (__builtin_expect(const_derived, 0))
    {
        tape_cc_fold_operands(cc, a, b);
    }
    // tape_cc_decay's two tests as one: an array, a function, a long double, a bit-field or a record takes the rare
    // path, where an array's or a function's designator compared with a null pointer constant is looked at first.
    uint32_t ca = tape_cc_class(cc, a->type);
    uint32_t cb = tape_cc_class(cc, b->type);
    // (In a hint's operand a volatile qualifier at any level takes it too, TapeCC.hint_volatiles: an object an operator
    // reads in place is read there, #4207.)
    if (__builtin_expect((ca >= TAPE_CLASS_F80) | (cb >= TAPE_CLASS_F80) | (((a->type | b->type) & cc->hint_volatiles) != 0), 0))
    {
        if (cc->hint_volatiles != 0)
        {
            tape_cc_hint_operands(cc, a, b);
        }
        tape_cc_binary_designators(cc, token, a, b, ca, cb);
        ca = ca >= TAPE_CLASS_F80 ? tape_cc_decay_slow(cc, a, ca) : ca;
        cb = cb >= TAPE_CLASS_F80 ? tape_cc_decay_slow(cc, b, cb) : cb;
    }
    // A narrower integer shifted by a 128-bit count known at run time (#4246) is the narrower shift, not a
    // 128-bit one: the count's low half is made 64 bits here, before tape_cc_binary_wide could give the result
    // a 128-bit type.
    if (__builtin_expect((token == TAPE_SHL || token == TAPE_SHR) && tape_class_in(cb, BUSTER_TAPE_CLASSES_WIDE128), 0))
    {
        tape_cc_wide_shift_count(cc, token, b, ca, &cb);
    }
#if BUSTER_TAPE_WALL
    if (token >= TAPE_LT && token <= TAPE_NE)
    {
        BUSTER_TAPE_WALL_COMPARE(cc, token, a, b, ca, cb);
    }
#endif
    if (__builtin_expect(!tape_class_in(ca, BUSTER_TAPE_CLASSES_INTEGER) || !tape_class_in(cb, BUSTER_TAPE_CLASSES_INTEGER), 0))
    {
        if (ca == TAPE_CLASS_PTR || cb == TAPE_CLASS_PTR)
        {
            // A pointer beside a 128-bit integer is a pointer's operation, not a 128-bit one (#4205).
            if (__builtin_expect(((BUSTER_TAPE_CLASS_BIT(ca) | BUSTER_TAPE_CLASS_BIT(cb)) & BUSTER_TAPE_CLASSES_WIDE128) != 0, 0))
            {
                tape_cc_wide_index(cc, token, a, b, &ca, &cb);
            }
            tape_cc_binary_pointer(cc, token, a, b, ca, cb);
        }
        else if (tape_class_in(ca, BUSTER_TAPE_CLASSES_SCALAR) && tape_class_in(cb, BUSTER_TAPE_CLASSES_SCALAR))
        {
            // An integer constant the usual arithmetic conversions make the other operand's float or double: clang's
            // -Wimplicit-const-int-float-conversion where it isn't exact (#4726), as at an assignment.
            const uint32_t integers = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128;
            if (__builtin_expect((((uint32_t)(a->kind == TAPE_VALUE_IMM) & (uint32_t)tape_class_in(ca, integers)) | ((uint32_t)(b->kind == TAPE_VALUE_IMM) & (uint32_t)tape_class_in(cb, integers))) != 0, 0))
            {
                tape_cc_float_operand_check(cc, a, b, ca, cb);
            }
            // (#pragma clang fp eval_method(extended): a long double's operation, tape_cc_fp_eval.)
            if (__builtin_expect(tape_cc_fp_eval(cc) == TAPE_CLASS_F80, 0))
            {
                tape_cc_binary_f80(cc, token, a, b, ca, cb);
            }
            else if (__builtin_expect(cc->fma_fuse != 0, 0))
            {
                tape_cc_fma_fuse(cc, token, a, b, ca, cb);
            }
            else
            {
                tape_cc_binary_float(cc, token, a, b, ca, cb);
            }
        }
        else if (tape_class_in(ca, BUSTER_TAPE_CLASSES_COMPLEX) || tape_class_in(cb, BUSTER_TAPE_CLASSES_COMPLEX))
        {
            tape_cc_complex_binary(cc, token, a, b, ca, cb);
        }
        else if (__builtin_expect(ca == TAPE_CLASS_F128 || cb == TAPE_CLASS_F128, 0))
        {
            tape_cc_binary_f128(cc, token, a, b, ca, cb);
        }
        else if (ca == TAPE_CLASS_F80 || cb == TAPE_CLASS_F80)
        {
            tape_cc_binary_f80(cc, token, a, b, ca, cb);
        }
        else if (tape_class_in(ca, BUSTER_TAPE_CLASSES_WIDE128) || tape_class_in(cb, BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_binary_wide(cc, token, a, b, ca, cb);
        }
        else if (__builtin_expect(ca == TAPE_CLASS_BITINT || cb == TAPE_CLASS_BITINT, 0))
        {
            // (c_tape_bitint.c's, #4252.)
            tape_cc_bitint_equality(cc, token, a, b, ca, cb);
        }
        else if (!tape_cc_vector_binary(cc, token, a, b))
        {
            tape_cc_bail(cc, "an operator on operands that aren't scalar");
        }
    }
    else
    {
        const uint32_t pa = tape_class_promote(ca);
        const uint32_t pb = tape_class_promote(cb);
        const bool shift = token == TAPE_SHL || token == TAPE_SHR;
        const uint32_t cls = shift ? pa : (pa > pb ? pa : pb);
        const bool compare = token >= TAPE_LT && token <= TAPE_NE;
        const uint32_t type = compare ? BUSTER_TAPE_T_INT : tape_arithmetic_type(cls, a->type, shift ? BUSTER_TAPE_T_VOID : b->type);
        if (a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM)
        {
            const TapeConst x = { .value = a->imm, .is_unsigned = (uint8_t)!tape_class_in(pa, BUSTER_TAPE_CLASSES_SIGNED), .is_wide = (uint8_t)tape_class_in(pa, BUSTER_TAPE_CLASSES_WIDE) };
            const TapeConst y = { .value = b->imm, .is_unsigned = (uint8_t)!tape_class_in(pb, BUSTER_TAPE_CLASSES_SIGNED), .is_wide = (uint8_t)tape_class_in(pb, BUSTER_TAPE_CLASSES_WIDE) };
            const uint32_t questioned = BUSTER_TAPE_QUESTIONABLE(token) ? tape_const_questioned(token, x, y) : BUSTER_TAPE_QUESTION_NONE;
            if (__builtin_expect(questioned != BUSTER_TAPE_QUESTION_NONE, 0) &&
                (questioned == BUSTER_TAPE_QUESTION_ALWAYS || (questioned == BUSTER_TAPE_QUESTION_EVALUATED ? BUSTER_TAPE_LIVE(cc) : tape_cc_diagnosed(cc))))
            {
                tape_cc_bail(cc, "a constant operation the full pipeline questions (a shift, a division by zero, an overflow)");
            }
            if (__builtin_expect(compare && ((a->type & b->type) & BUSTER_TAPE_ENUM_BITS) == BUSTER_TAPE_ENUM_BITS, 0))
            {
                tape_cc_enum_compare(cc, a->type, b->type);
            }
            const TapeConst r = tape_const_binary(token, x, y);
            a->imm = r.value;
            a->type = type;
        }
        else if (compare)
        {
            // Two enums' values compared: one test of both handles' top bits (#3820).
            if (__builtin_expect(((a->type & b->type) & BUSTER_TAPE_ENUM_BITS) == BUSTER_TAPE_ENUM_BITS, 0))
            {
                tape_cc_enum_compare(cc, a->type, b->type);
            }
            // The constant, if there is one, on the right.
            if (a->kind == TAPE_VALUE_IMM)
            {
                const TapeValue swap = *a;
                *a = *b;
                *b = swap;
                const uint32_t c = ca;
                ca = cb;
                cb = c;
                token = tape_token_swapped[token];
            }
            // A constant outside the other operand's range (its type's: a bit-field's is its declared type's), or an
            // unsigned long past INT64_MAX, whose 64 bits aren't its value, is looked at further:
            // -Wtautological-constant-out-of-range-compare (#3820). An array's or a function's designator against
            // null takes the pointer's path, which asks.
            if (__builtin_expect((b->kind == TAPE_VALUE_IMM) &
                                 (((uint64_t)b->imm - (uint64_t)tape_class_low[ca] > (uint64_t)tape_class_high[ca] - (uint64_t)tape_class_low[ca]) |
                                  ((cb == TAPE_CLASS_U64) & (b->imm < 0))), 0))
            {
                tape_cc_compare_questioned(cc, token, a, b);
            }
            const bool wide = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE);
            const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
            tape_cc_ready(cc, a);
            const bool a_memory = ((BUSTER_TAPE_KINDS_MEMORY >> a->kind) & 1u) != 0;
            // An object compared with a constant in place: at the common class's width, or a byte with a constant
            // its type holds (the comparison of the promoted values is then the bytes').
            if (b->kind == TAPE_VALUE_IMM && a_memory && b->imm == (int64_t)(int32_t)b->imm &&
                (tape_class_sizes[ca] == tape_class_sizes[cls] ||
                 ((ca == TAPE_CLASS_U8 || ca == TAPE_CLASS_BOOL) && b->imm >= 0 && b->imm <= 255) || (ca == TAPE_CLASS_I8 && b->imm >= -128 && b->imm <= 127) ||
                 (ca == TAPE_CLASS_U16 && b->imm >= 0 && b->imm <= 65535) || (ca == TAPE_CLASS_I16 && b->imm >= -32768 && b->imm <= 32767)))
            {
                tape_x_alu_mi(cc, TAPE_ALU_CMP, a, (int32_t)b->imm, tape_class_sizes[ca]);
                tape_cc_release(cc, a);
                a->reg = tape_cc_of_token[token][!(is_signed && ca != TAPE_CLASS_U8 && ca != TAPE_CLASS_U16 && ca != TAPE_CLASS_BOOL)];
            }
            else
            {
                tape_cc_arith_reg(cc, a, ca, cls);
                if (b->kind == TAPE_VALUE_IMM && b->imm == (int64_t)(int32_t)b->imm)
                {
                    if (b->imm == 0)
                    {
                        tape_x_rr(cc, 0x85 | (wide ? BUSTER_TAPE_X_W : 0u), a->reg, a->reg);
                    }
                    else
                    {
                        tape_x_alu_ri(cc, TAPE_ALU_CMP, a->reg, (int32_t)b->imm, wide);
                    }
                }
                else
                {
                    tape_cc_ready(cc, b);
                    if (tape_cc_direct_memory(b, cb, cls))
                    {
                        tape_x_rm(cc, 0x3b | (wide ? BUSTER_TAPE_X_W : 0u), a->reg, b, 0);
                    }
                    else
                    {
                        tape_cc_arith_reg(cc, b, cb, cls);
                        tape_x_rr(cc, 0x39 | (wide ? BUSTER_TAPE_X_W : 0u), b->reg, a->reg);
                    }
                    tape_cc_release(cc, b);
                }
                cc->gp_free |= 1u << a->reg;
                a->reg = tape_cc_of_token[token][!is_signed];
            }
            cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
            a->kind = TAPE_VALUE_FLAGS;
            a->index = 0;
            a->flags = 0;
            a->imm = 0;
            a->type = BUSTER_TAPE_T_INT;
        }
        else if (tape_binary_precs[token] != 12u && tape_binary_precs[token] > 8u)
        {
            tape_cc_binary_special(cc, token, a, b, ca, cb, cls);
            a->type = type;
            if (const_derived && a->kind == TAPE_VALUE_REG)
            {
                a->flags |= BUSTER_TAPE_VALUE_CONST_DERIVED;
            }
        }
        else
        {
            // + - & ^ |: a register and a register, an object or a constant.
            const bool wide = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE);
            const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
            const uint32_t alu = tape_alu_of_token[token];
            if (token != TAPE_MINUS && b->kind == TAPE_VALUE_REG && a->kind != TAPE_VALUE_REG)
            {
                const TapeValue swap = *a;
                *a = *b;
                *b = swap;
                const uint32_t c = ca;
                ca = cb;
                cb = c;
            }
            tape_cc_arith_reg(cc, a, ca, cls);
            if (b->kind == TAPE_VALUE_IMM && b->imm == (int64_t)(int32_t)b->imm)
            {
                if (b->imm != 0 || alu == TAPE_ALU_AND)
                {
                    tape_x_alu_ri(cc, alu, a->reg, (int32_t)b->imm, wide);
                }
            }
            else
            {
                tape_cc_ready(cc, b);
                if (tape_cc_direct_memory(b, cb, cls))
                {
                    tape_x_rm(cc, ((alu << 3) | 3u) | w, a->reg, b, 0);
                }
                else
                {
                    tape_cc_arith_reg(cc, b, cb, cls);
                    tape_x_rr(cc, ((alu << 3) | 1u) | w, b->reg, a->reg);
                }
                tape_cc_release(cc, b);
                cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
            }
            a->type = type;
            a->flags = (uint8_t)(const_derived && a->kind == TAPE_VALUE_REG ? BUSTER_TAPE_VALUE_CONST_DERIVED : 0u);
        }
        // (An operator's result isn't the literal either of its operands was, for -Wstring-plus-char: #4729. A
        // comparison's FLAGS value keeps its arms bits, which this never touches.)
        if (__builtin_expect(a->kind == TAPE_VALUE_IMM && (a->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
        {
            a->flags &= (uint8_t)~BUSTER_TAPE_VALUE_CHAR;
        }
    }
    if (__builtin_expect(const_derived, 0))
    {
        tape_cc_fold_note(cc, a, token, cc->fold_both, cc->fold_x, cc->fold_y);
    }
}

// tape_cc_binary for a compound assignment, ++ and -- under #pragma clang fp eval_method (#4248, tape_cc_fp_eval). Clang
// promotes only a compound assignment's right operand, where it is floating (its usual arithmetic conversions for a
// compound assignment), and neither operand of ++ or --: the operation's left operand keeps its type, so `f += 1` adds
// floats where `f = f + 1` adds doubles. The method is set aside for the operation, its right operand promoted first.
static __attribute__((noinline, cold)) void tape_cc_binary_held(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b)
{
    TapeValue* const slot = cc->bindings + BUSTER_TAPE_FP_SLOT;
    const int64_t state = slot->imm;
    const uint32_t eval = tape_cc_fp_eval(cc);
    const uint32_t cb = tape_cc_class(cc, b->type);
    if (tape_class_in(cb, BUSTER_TAPE_CLASSES_FLOAT) && eval > cb)
    {
        if (b->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, b);
        }
        tape_cc_convert(cc, b, cb, eval == TAPE_CLASS_F80 ? BUSTER_TAPE_T_LDOUBLE : BUSTER_TAPE_T_DOUBLE);
    }
    slot->imm = state & ~(int64_t)BUSTER_TAPE_FP_EVAL;
    tape_cc_binary(cc, token, a, b);
    slot->imm = state;
}

// A unary operator on the top value: - ~ ! +.
// -v of a float or a double: a constant's sign changed, or the sign bit flipped by an xor with it, made in another
// register.
static void tape_cc_float_negate(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    if (v->kind == TAPE_VALUE_IMM)
    {
        v->imm = tape_double_imm(-tape_imm_double(v->imm));
    }
    else
    {
        tape_cc_to_xmm(cc, v, cls);
        const uint32_t sign = tape_cc_xmm_alloc(cc);
        tape_x_mov_ri(cc, TAPE_R11, cls == TAPE_CLASS_F32 ? 0x80000000ll : INT64_MIN, true);
        tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | BUSTER_TAPE_X_W, sign, TAPE_R11);
        tape_x_rr(cc, 0x57 | BUSTER_TAPE_X_0F, v->reg, sign);
        cc->xmm_free |= 1u << sign;
    }
}

// A unary operator's float or double operand that #pragma clang fp eval_method promotes (#4248, tape_cc_fp_eval): +
// and - of the value converted to a double, or to a long double, whose type is the result's.
static __attribute__((noinline, cold)) void tape_cc_unary_evaluated(TapeCC* cc, uint32_t token, TapeValue* v, uint32_t cls)
{
    const uint32_t eval = tape_cc_fp_eval(cc);
    if (token != TAPE_MINUS && token != TAPE_PLUS)
    {
        tape_cc_bail(cc, "~ of a floating value");
    }
    else
    {
        tape_cc_convert(cc, v, cls, eval == TAPE_CLASS_F80 ? BUSTER_TAPE_T_LDOUBLE : BUSTER_TAPE_T_DOUBLE);
        if (token == TAPE_MINUS && eval == TAPE_CLASS_F80)
        {
            tape_cc_f80_negate(cc, v);
        }
        else if (token == TAPE_MINUS)
        {
            tape_cc_float_negate(cc, v, eval);
        }
    }
}

static void tape_cc_unary(TapeCC* cc, uint32_t token, TapeValue* v)
{
    // (An operand clang folds from a const object's read makes the result one a conversion may question (#4584); its
    // value, where the path knows it, makes the result's, #4252.)
    const bool const_derived = BUSTER_TAPE_CONST_FOLDED(v) || BUSTER_TAPE_CONST_DERIVED(v);
    if (__builtin_expect(const_derived, 0))
    {
        cc->fold_both = tape_cc_fold_operand(cc, v, &cc->fold_x);
    }
    const uint32_t cls = tape_cc_decay(cc, v);
    if (token == TAPE_BANG)
    {
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
        {
            tape_cc_bail(cc, "! of a value that isn't scalar");
        }
        else if (v->kind == TAPE_VALUE_IMM)
        {
            v->imm = !tape_cc_imm_truth(cc, v, cls);
            v->type = BUSTER_TAPE_T_INT;
        }
        else
        {
            tape_cc_to_flags(cc, v, cls);
            const uint32_t true_list = v->true_list;
            v->true_list = v->false_list;
            v->false_list = true_list;
            v->reg ^= 1u;
        }
    }
    else if (__builtin_expect(tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT) && tape_cc_fp_eval(cc) > cls, 0))
    {
        tape_cc_unary_evaluated(cc, token, v, cls);
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
    {
        if (token == TAPE_MINUS)
        {
            tape_cc_float_negate(cc, v, cls);
        }
        else if (token != TAPE_PLUS)
        {
            tape_cc_bail(cc, "~ of a floating value");
        }
    }
    else if (cls == TAPE_CLASS_F80)
    {
        if (token == TAPE_MINUS)
        {
            tape_cc_f80_negate(cc, v);
        }
        else if (token != TAPE_PLUS)
        {
            tape_cc_bail(cc, "~ of a floating value");
        }
    }
    else if (cls == TAPE_CLASS_F128)
    {
        if (token == TAPE_MINUS)
        {
            tape_cc_f128_negate(cc, v);
        }
        else if (token != TAPE_PLUS)
        {
            tape_cc_bail(cc, "~ of a floating value");
        }
    }
    else if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
    {
        if (tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX))
        {
            tape_cc_complex_unary(cc, token, v, cls);
        }
        else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128))
        {
            // A 128-bit -x as 0 - x and ~x as ~0 ^ x (#3820): a constant's folded, its signed overflow questioned as
            // clang's, else made in a temporary; +x is x.
            if (token != TAPE_PLUS)
            {
                TapeValue other = { .type = v->type, .kind = TAPE_VALUE_IMM, .imm = -(int64_t)(token == TAPE_TILDE), .flags = BUSTER_TAPE_VALUE_WIDE_SIGNED };
                tape_cc_binary_wide(cc, token == TAPE_TILDE ? TAPE_CARET : TAPE_MINUS, &other, v, cls, cls);
                *v = other;
            }
        }
        else if (cls != TAPE_CLASS_RECORD || !tape_cc_vector_unary(cc, token, v))
        {
            tape_cc_bail(cc, "a unary operator on a value that isn't arithmetic");
        }
    }
    else
    {
        const uint32_t promoted = tape_class_promote(cls);
        const uint32_t type = tape_arithmetic_type(promoted, v->type, BUSTER_TAPE_T_VOID);
        if (v->kind == TAPE_VALUE_IMM)
        {
            // -INT_MIN or -LLONG_MIN: signed overflow, -Winteger-overflow's where it is evaluated (#4333), as the binary
            // operators' (tape_const_questioned).
            const int64_t least = promoted == TAPE_CLASS_I64 ? INT64_MIN : INT32_MIN;
            if (__builtin_expect(token == TAPE_MINUS && (promoted == TAPE_CLASS_I32 || promoted == TAPE_CLASS_I64) && tape_imm_normalize(promoted, v->imm) == least, 0) &&
                BUSTER_TAPE_LIVE(cc))
            {
                tape_cc_bail_warning(cc, "a constant's negation that overflows (-Winteger-overflow)");
            }
            const int64_t value = token == TAPE_MINUS ? (int64_t)(0u - (uint64_t)v->imm) : (token == TAPE_TILDE ? ~v->imm : v->imm);
            v->imm = tape_imm_normalize(promoted, value);
        }
        else if (token != TAPE_PLUS)
        {
            tape_cc_arith_reg(cc, v, cls, promoted);
            tape_x_rr(cc, 0xf7 | (tape_class_in(promoted, BUSTER_TAPE_CLASSES_WIDE) ? BUSTER_TAPE_X_W : 0u), token == TAPE_MINUS ? 3u : 2u, v->reg);
        }
        else if (cls != promoted)
        {
            tape_cc_arith_reg(cc, v, cls, promoted);
        }
        v->type = type;
        v->flags = (uint8_t)(const_derived && v->kind == TAPE_VALUE_REG ? BUSTER_TAPE_VALUE_CONST_DERIVED : 0u);
        if (__builtin_expect(const_derived, 0))
        {
            // (-x as 0 - x, ~x as x ^ -1, +x as x | 0, in the promoted class.)
            const uint32_t as = token == TAPE_MINUS ? TAPE_MINUS : (token == TAPE_TILDE ? TAPE_CARET : (token == TAPE_PLUS ? TAPE_PIPE : 0u));
            tape_cc_fold_note(cc, v, as, cc->fold_both, token == TAPE_MINUS ? 0 : cc->fold_x, token == TAPE_MINUS ? cc->fold_x : (token == TAPE_TILDE ? -1 : 0));
        }
    }
    // A unary operator's value is no object, its type unqualified as clang's rvalue: a register's or a temporary's
    // (#4683; a unary + leaves an object in memory, which tape_cc_not_object marks).
    v->type = ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0 && token == TAPE_PLUS ? v->type : tape_cc_unqualified(v->type);
}

// ---------------------------------------------------------------------------------------------------------------------
// Places.

// *p: the object a pointer value points to. `unary`: the operator `*` itself (not ->, an index or a builtin's), where
// a null pointer constant's object is clang's -Wnull-dereference, a run-time diagnostic (#3820; wider for a volatile
// one, and for &*).
static inline void tape_cc_deref(TapeCC* cc, TapeValue* v, bool unary)
{
    const uint32_t cls = tape_cc_decay(cc, v);
    if (__builtin_expect(cls != TAPE_CLASS_PTR, 0))
    {
        tape_cc_bail(cc, "* of a value that isn't a pointer");
    }
    else
    {
        const uint32_t pointee = tape_cc_pointee(cc, v->type);
        // (Through a const pointer to a const object (#4584): clang folds the element it reads there. A const
        // pointer's own qualifiers say so where its binding's const mark, which a pointer's declaration does not set,
        // does not: a static one's, whose initializer is a constant, and a local one's whose initializer may be one
        // (BUSTER_TAPE_LOCAL_CONST_POINTER, #4252; not a call's value, nor one made from a local's).)
        const bool const_derived =
            (BUSTER_TAPE_CONST_READ(v) ||
             (((v->kind == TAPE_VALUE_GLOBAL) | ((v->kind == TAPE_VALUE_LOCAL) & ((v->sym & BUSTER_TAPE_LOCAL_CONST_POINTER) != 0))) &&
              (tape_cc_own_qualifiers(v->type) & BUSTER_TAPE_QUALIFIER_CONST) != 0)) &&
            (tape_cc_own_qualifiers(pointee) & BUSTER_TAPE_QUALIFIER_CONST) != 0;
        switch (v->kind)
        {
            case TAPE_VALUE_LOCAL:
            {
                // A local pointer, seven of ten of sqlite3.c's members' bases: one load whose bytes are all known
                // here but the register and the frame's offset.
                const uint32_t reg = tape_cc_gp_alloc(cc);
                BUSTER_TAPE_X_LOCAL(cc, 0x8b | BUSTER_TAPE_X_W, reg, v);
                v->kind = TAPE_VALUE_IND;
                v->reg = (uint8_t)reg;
                v->index = 0;
                v->disp = 0;
                v->sym = 0;
                break;
            }
            case TAPE_VALUE_ADDR_LOCAL: v->kind = TAPE_VALUE_LOCAL; break;
            case TAPE_VALUE_ADDR_GLOBAL: v->kind = TAPE_VALUE_GLOBAL; break;
            case TAPE_VALUE_REG:
                v->kind = TAPE_VALUE_IND;
                v->index = 0;
                v->disp = 0;
                v->sym = 0;
                break;
            case TAPE_VALUE_REG_DISP:
                v->kind = TAPE_VALUE_IND;
                v->index = 0;
                break;
            case TAPE_VALUE_IMM:
                if (unary && v->imm == 0 && tape_cc_diagnosed(cc))
                {
                    tape_cc_bail(cc, "* of a null pointer constant (-Wnull-dereference)");
                }
                __attribute__((fallthrough));
            default:
                tape_cc_to_reg(cc, v, TAPE_CLASS_PTR);
                v->kind = TAPE_VALUE_IND;
                v->index = 0;
                v->disp = 0;
                v->sym = 0;
                break;
        }
        v->flags = (uint8_t)(const_derived && v->kind == TAPE_VALUE_IND ? BUSTER_TAPE_VALUE_CONST_DERIVED : 0u);
        v->type = pointee;
    }
}

// A value that is no object, though it may sit in memory (#3820): a comma's, a cast's, a unary +'s. An array or a
// function decays; anything else in memory is marked (BUSTER_TAPE_VALUE_TEMPORARY), not loaded, so that an assignment,
// ++, -- or & of it leaves as clang's error and its use as an operand costs nothing more.
static __attribute__((noinline, cold)) void tape_cc_not_object(TapeCC* cc, TapeValue* v)
{
    const uint32_t cls = tape_cc_class(cc, v->type);
    if (cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_FUNCTION)
    {
        tape_cc_decay(cc, v);
    }
    else if (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
    {
        v->flags |= BUSTER_TAPE_VALUE_TEMPORARY;
    }
}

// &x: an object's address.
static void tape_cc_address(TapeCC* cc, TapeValue* v)
{
    if (__builtin_expect(v->kind == TAPE_VALUE_LOCAL && ((v->sym & BUSTER_TAPE_LOCAL_REGISTER) | BUSTER_TAPE_X_HOME(v)) != 0, 0))
    {
        // A register object's address: clang's error (#3820). A home's has none, and the census that made it saw no
        // `&` before its name: a path that takes an address unseen leaves rather than read the frame.
        tape_cc_bail(cc, (v->sym & BUSTER_TAPE_LOCAL_REGISTER) != 0 ? "the address of a register object" : "the address of a home");
    }
    const uint32_t cls = tape_cc_class(cc, v->type);
    tape_cc_ready(cc, v);
    if (cls == TAPE_CLASS_BITFIELD)
    {
        tape_cc_bail(cc, "the address of a bit-field");
    }
    else
    {
        if (__builtin_expect(cls == TAPE_CLASS_FUNCTION, 0))
        {
            tape_cc_function_address(cc, v);
        }
        switch (v->kind)
        {
            // (A local's address is taken: -fstack-protector-strong's (#4251), read at the function's end, a store here.)
            case TAPE_VALUE_LOCAL: v->kind = TAPE_VALUE_ADDR_LOCAL; cc->guard_addressed = true; break;
            case TAPE_VALUE_GLOBAL: v->kind = TAPE_VALUE_ADDR_GLOBAL; break;
            case TAPE_VALUE_IND:
                if (v->reg == TAPE_RBP && v->index == 0)
                {
                    v->kind = TAPE_VALUE_ADDR_LOCAL;
                    cc->guard_addressed = true;
                }
                else
                {
                    tape_cc_collapse(cc, v);
                    v->kind = v->disp == 0 ? TAPE_VALUE_REG : TAPE_VALUE_REG_DISP;
                }
                break;
            default: tape_cc_bail(cc, "the address of something that isn't an object"); break;
        }
        v->type = tape_cc_pointer_to(cc, v->type);
        v->flags = 0;
    }
}

// Whether two values are the same, all 16 bytes.
static inline bool tape_cc_value_same(const TapeValue* a, const TapeValue* b)
{
    uint64_t x[2];
    uint64_t y[2];
    memcpy(x, a, sizeof(x));
    memcpy(y, b, sizeof(y));
    return ((x[0] ^ y[0]) | (x[1] ^ y[1])) == 0;
}

// A member access `v` of the record `record`, in a unit with a packed record (#4109): whether it is a packed record's
// member whose type wants more alignment than packing gives, a scalar, a record, an array or a pointer, as clang's
// RefersToMemberWithReducedAlignment finds it: of a packed record, or of a record that is itself such a member (`through`,
// the record's value having been TapeCC.misaligned). The value is kept for `&` (tape_cc_address_packed) until the next
// member access; a member of alignment 1 (a char's, a packed record's) is none. (Narrower than clang where a packed
// record's own alignment or a member's offset gives the member its alignment all the same: the unit leaves needlessly.)
static __attribute__((noinline, cold)) void tape_cc_member_packed(TapeCC* cc, const TapeValue* v, uint32_t record, bool through)
{
    const bool packed = through || (cc->types[record >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_PACKED) != 0;
    const bool misaligned = packed && ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0 && tape_cc_class(cc, v->type) != TAPE_CLASS_BITFIELD &&
                            tape_cc_align(cc, v->type) > 1u;
    cc->misaligned = misaligned ? *v : (TapeValue){ .kind = TAPE_VALUE_NONE };
}

// x.name (arrow false) or p->name.
static inline __attribute__((always_inline)) void tape_cc_member(TapeCC* cc, TapeValue* v, uint32_t name, bool arrow)
{
    BUSTER_TAPE_STREAM_MEMBER(cc, v, name, arrow);
    // (In a unit with a packed record: whether the record's value is such a member, tape_cc_member_packed.)
    const bool through = __builtin_expect(cc->packed_records != 0, 0) && !arrow && tape_cc_value_same(v, &cc->misaligned);
    if (arrow)
    {
        tape_cc_deref(cc, v, false);
    }
    const uint32_t type = v->type;
    const uint64_t member = (type & BUSTER_TAPE_TYPE_DEPTH) == 0 ? tape_cc_member_find(cc, type >> BUSTER_TAPE_TYPE_SHIFT, name) : 0u;
    if (__builtin_expect(member == 0, 0))
    {
        tape_cc_bail(cc, "a member the value's type doesn't have");
    }
    else
    {
        // A member's own qualifiers include those of the record through which it was reached; a pointer member of a
        // const record is marked as a place too (BUSTER_TAPE_VALUE_OWN_CONST, which the assignment's check reads, #3820).
        // Bit 63 carries the precomputed underaligned flag (BUSTER_TAPE_MEMBER_UNDERALIGNED), avoiding two cc->types[]
        // loads on every member access (#3743).
        const uint32_t member_type = (uint32_t)member;
        const uint32_t member_offset = (uint32_t)(member >> 32) & BUSTER_TAPE_MEMBER_OFFSET_MASK;
        v->disp += (int32_t)member_offset;
        v->type = member_type;
        cc->underaligned_members += (uint32_t)(member >> 63);
        if (__builtin_expect((type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) != 0, 0))
        {
            v->type = tape_cc_qualify(cc, member_type, tape_cc_own_qualifiers(type));
            v->flags |= (uint8_t)(tape_cc_is_pointer(member_type) && (type & BUSTER_TAPE_TYPE_CONST) != 0 ? BUSTER_TAPE_VALUE_OWN_CONST : 0u);
        }
        // (A member of a record that is no object is none either: the mark stays, and an array member's decay drops
        // it, as its elements are objects all the same.)
        if (__builtin_expect(cc->packed_records != 0, 0))
        {
            tape_cc_member_packed(cc, v, type, through);
        }
    }
}

// A constant subscript's bound (c_tape_expr.c, beside the operators' flags it reads).
static __attribute__((noinline, cold)) void tape_cc_bounds_check(TapeCC* cc, const TapeValue* array, const TapeValue* index, uint32_t follow);
// A pointer's constant subscript past the address space (c_tape_expr.c, #4461).
static __attribute__((noinline, cold)) void tape_cc_bounds_pointer(TapeCC* cc, const TapeValue* index, uint32_t cls, bool wide, uint64_t size);

// a[i]: the element. `a` is the value below the top, `i` the top; the result replaces `a`. `follow` is the token after
// the `]`.
static void tape_cc_index(TapeCC* cc, TapeValue* a, TapeValue* i, uint32_t follow)
{
    // (The bound is the array's, before its decay. An index above an array's elements is rare: the check's call is.)
    const bool reversed = a->kind == TAPE_VALUE_IMM;
    const TapeValue* const array = reversed ? i : a;
    const TapeValue* const index = reversed ? a : i;
    if (__builtin_expect(index->kind == TAPE_VALUE_IMM && (array->type & BUSTER_TAPE_TYPE_DEPTH) == 0, 0) &&
        cc->types[array->type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_ARRAY && (uint64_t)index->imm >= cc->types[array->type >> BUSTER_TAPE_TYPE_SHIFT].count)
    {
        tape_cc_bounds_check(cc, array, index, follow);
    }
    if (i->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, i);
    }
    uint32_t ca = tape_cc_decay(cc, a);
    uint32_t ci = tape_cc_decay(cc, i);
    if (ca != TAPE_CLASS_PTR && ci == TAPE_CLASS_PTR)
    {
        const TapeValue swap = *a;
        *a = *i;
        *i = swap;
        const uint32_t c = ca;
        ca = ci;
        ci = c;
    }
    // A 128-bit index, narrowed to 64 bits as clang's (#4205).
    const bool wide = tape_class_in(ci, BUSTER_TAPE_CLASSES_WIDE128);
    if (__builtin_expect(wide, 0) && ca == TAPE_CLASS_PTR)
    {
        tape_cc_wide_index(cc, TAPE_PLUS, a, i, &ca, &ci);
    }
    if (ca != TAPE_CLASS_PTR || !tape_class_in(ci, BUSTER_TAPE_CLASSES_INTEGER))
    {
        if (ca != TAPE_CLASS_RECORD || !tape_cc_vector_index(cc, a, i, ci))
        {
            tape_cc_bail(cc, "a subscript whose operands aren't a pointer and an integer");
        }
    }
    else
    {
        const uint32_t element = tape_cc_pointee(cc, a->type);
        const int64_t size = tape_cc_size(cc, element);
        // (A pointer to a function has no elements: clang's error, #4343.)
        if (__builtin_expect(!tape_cc_type_complete(cc, element) && tape_cc_is_variable(cc, element), 0))
        {
            tape_cc_vla_index(cc, a, i, ci, element);
        }
        else
        {
        if (!tape_cc_type_complete(cc, element) || tape_cc_class(cc, element) == TAPE_CLASS_FUNCTION)
        {
            tape_cc_bail(cc, "a subscript of a pointer to an incomplete type or a function");
        }
        if (i->kind == TAPE_VALUE_IMM)
        {
            // The element after the indexed one past 64 bits of address (a 128-bit index's next one doesn't wrap):
            // the cold call decides clang's -Warray-bounds of a pointer (#4461).
            uint64_t end = 0;
            const uint64_t next = (uint64_t)i->imm + 1u;
            if (__builtin_expect(__builtin_mul_overflow(next, (uint64_t)size, &end) | ((next == 0) & wide & (size != 0)), 0))
            {
                tape_cc_bounds_pointer(cc, i, ci, wide, (uint64_t)size);
            }
            const uint64_t offset = (uint64_t)i->imm * (uint64_t)size;
            const int64_t disp = (int64_t)((uint64_t)((a->kind == TAPE_VALUE_ADDR_LOCAL || a->kind == TAPE_VALUE_ADDR_GLOBAL || a->kind == TAPE_VALUE_REG_DISP) ? (int64_t)a->disp : 0) + offset);
            if (disp != (int64_t)(int32_t)disp)
            {
                tape_cc_binary_pointer(cc, TAPE_PLUS, a, i, ca, ci);
                tape_cc_deref(cc, a, false);
            }
            else
            {
                const bool const_derived = BUSTER_TAPE_CONST_DERIVED(a) &&
                                           (tape_cc_own_qualifiers(element) & BUSTER_TAPE_QUALIFIER_CONST) != 0;
                switch (a->kind)
                {
                    case TAPE_VALUE_ADDR_LOCAL: a->kind = TAPE_VALUE_LOCAL; break;
                    case TAPE_VALUE_ADDR_GLOBAL: a->kind = TAPE_VALUE_GLOBAL; break;
                    case TAPE_VALUE_REG_DISP:
                        a->kind = TAPE_VALUE_IND;
                        a->index = 0;
                        break;
                    default:
                        tape_cc_to_reg(cc, a, TAPE_CLASS_PTR);
                        a->kind = TAPE_VALUE_IND;
                        a->index = 0;
                        a->sym = 0;
                        break;
                }
                a->disp = (int32_t)disp;
                a->flags = (uint8_t)(const_derived && a->kind == TAPE_VALUE_IND ? BUSTER_TAPE_VALUE_CONST_DERIVED : 0u);
                a->type = element;
            }
        }
        else
        {
            // The index as a 64-bit value in a register; the base a register, or rbp for a local array.
            if (ci != TAPE_CLASS_I64 && ci != TAPE_CLASS_U64)
            {
                tape_cc_convert(cc, i, ci, tape_class_in(ci, BUSTER_TAPE_CLASSES_SIGNED) || tape_class_in(ci, BUSTER_TAPE_CLASSES_NARROW) ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG);
            }
            tape_cc_to_reg(cc, i, TAPE_CLASS_I64);
            uint32_t scale = 0;
            if (size == 2 || size == 4 || size == 8)
            {
                scale = (uint32_t)__builtin_ctzll((uint64_t)size);
            }
            else if (size != 1)
            {
                if ((size & (size - 1)) == 0)
                {
                    tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, i->reg);
                    tape_x_imm8(cc, __builtin_ctzll((uint64_t)size));
                }
                else
                {
                    const bool small = size == (int64_t)(int8_t)size;
                    tape_x_rr(cc, (small ? 0x6bu : 0x69u) | BUSTER_TAPE_X_W, i->reg, i->reg);
                    const int32_t value = (int32_t)size;
                    memcpy(cc->cp, &value, 4);
                    cc->cp += small ? 1 : 4;
                }
            }
            int32_t disp = 0;
            uint32_t base;
            if (a->kind == TAPE_VALUE_ADDR_LOCAL)
            {
                base = TAPE_RBP;
                disp = a->disp;
            }
            else
            {
                if (a->kind == TAPE_VALUE_REG_DISP)
                {
                    disp = a->disp;
                    a->kind = TAPE_VALUE_REG;
                }
                else if (a->kind != TAPE_VALUE_REG)
                {
                    tape_cc_to_reg(cc, a, TAPE_CLASS_PTR);
                }
                base = a->reg;
            }
            a->kind = TAPE_VALUE_IND;
            a->reg = (uint8_t)base;
            a->index = (uint8_t)(BUSTER_TAPE_INDEX_PRESENT | (scale << 4) | i->reg);
            a->disp = disp;
            a->sym = 0;
            a->flags = 0;
            a->type = element;
        }
        }
    }
}

#include "buster/compiler/c_tape_f80.c"
#include "buster/compiler/c_tape_complex.c"
#include "buster/compiler/c_tape_bitint.c"
#include "buster/compiler/c_tape_half.c"

#endif
