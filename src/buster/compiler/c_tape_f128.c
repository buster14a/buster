// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's __float128 (#4246, #4243's step 2): IEEE binary128 in 16 bytes, aligned to 16, which the System
// V ABI passes in one vector register (SSE, SSEUP). Included by c_tape_expr.c after c_tape_i128.c, whose helper calls
// it shares; the shared files' branches that find the class TAPE_CLASS_F128 come here.
//
// Layout:
//   tape_cc_f128_value, tape_cc_f128_constant, _to_memory    the constants (entries of the 16-byte pool), objects
//   tape_cc_f128_parameter, _argument, _return, _va_arg      the calling convention: xmm0-7, then the stack
//   tape_cc_f128_result                                      a helper's or a call's result, xmm0, to a temporary
//   tape_cc_convert_f128                                     conversions with every arithmetic type and _Bool
//   tape_cc_binary_f128, tape_cc_f128_negate, _to_flags      operators, comparisons and truths
//
// A value is an object in memory or a constant, as a long double's is (c_tape_f80.c): an operation hands its operands to
// one of libgcc's helpers, as clang -O0 and the full pipeline call them (`__addtf3` ... `__fixunstfti`), and its result
// goes to a temporary of the frame. The expression's live registers are saved around each call (tape_cc_wide_save). A
// constant's 16 bytes are an entry of the pool 128-bit integers use (BUSTER_TAPE_VALUE_WIDE_POOL, always, so that its
// bytes are tape_cc_wide_halves'), folded with the host's own __float128, whose operations round correctly as clang's
// folding does. Under FENV_ACCESS or strict exceptions a constant operation is code, as a double's is.

#ifndef BUSTER_C_TAPE_F128_C
#define BUSTER_C_TAPE_F128_C

typedef __float128 TapeF128;

_Static_assert(sizeof(TapeF128) == 16u && sizeof(TapeF80) == 16u, "a __float128 constant is a pool entry");

// ---------------------------------------------------------------------------------------------------------------------
// Constants and objects.

// A __float128 constant's value.
static TapeF128 tape_cc_f128_value(const TapeCC* cc, const TapeValue* v)
{
    TapeF128 value;
    memcpy(&value, cc->f80_values + ((uint64_t)v->imm < cc->f80_count ? (uint64_t)v->imm : 0u), sizeof(value));
    return value;
}

// `v` made the __float128 constant `value`, a pool entry.
static void tape_cc_f128_constant(TapeCC* cc, TapeValue* v, TapeF128 value);

// glibc's binary128 reader (2.26 on), as the full pipeline reads q (c_check_literal_quad.c): correctly rounded, ties to
// even, as clang's APFloat reads the spelling. Without it a q constant leaves.
#if defined(__GLIBC__)
#if __GLIBC_PREREQ(2, 26)
#define BUSTER_TAPE_HAVE_QUAD_READER 1
#endif
#endif
#ifndef BUSTER_TAPE_HAVE_QUAD_READER
#define BUSTER_TAPE_HAVE_QUAD_READER 0
#endif
#if BUSTER_TAPE_HAVE_QUAD_READER
extern __float128 tape_strtof128(const char* spelling, char** end) __asm__("strtof128");
#endif

// A q constant's value (#4801), from its spelling: a magnitude that rounds to zero or to infinity is clang's
// -Wliteral-range, which leaves (a subnormal value is quiet).
static __attribute__((noinline, cold)) void tape_cc_f128_literal(TapeCC* cc, const TapeNumber* number, TapeValue* v)
{
    const Tape* const tape = cc->tape;
    TapeF128 value = 0;
    bool ok = false;
#if BUSTER_TAPE_HAVE_QUAD_READER
    if (number->text < tape->string_count)
    {
        errno = 0;
        value = tape_strtof128((const char*)(tape->string_bytes + tape->strings[number->text].offset), NULL);
        // (By its bits: the compiler's own full pipeline, which builds it in the bootstrap's first stage, has no
        // __float128 classification.)
        uint64_t halves[2];
        memcpy(halves, &value, sizeof(halves));
        const uint64_t magnitude_high = halves[1] & UINT64_C(0x7fffffffffffffff);
        const bool infinite = magnitude_high == UINT64_C(0x7fff000000000000) && halves[0] == 0;
        const bool zero = (magnitude_high | halves[0]) == 0;
        ok = !(errno != 0 && zero) && !infinite;
    }
#else
    (void)tape;
    (void)number;
#endif
    if (!ok)
    {
        tape_cc_bail(cc, "a __float128 constant out of the type's range, or one the host doesn't read");
    }
    tape_cc_f128_constant(cc, v, value);
}

static void tape_cc_f128_constant(TapeCC* cc, TapeValue* v, TapeF128 value)
{
    v->kind = TAPE_VALUE_IMM;
    v->reg = 0;
    v->index = 0;
    v->type = BUSTER_TAPE_T_FLOAT128;
    if (cc->f80_count >= cc->f80_capacity)
    {
        tape_cc_bail(cc, "more 128-bit and long double constants than the path keeps");
        v->imm = 0;
        v->flags = 0;
    }
    else
    {
        memcpy(cc->f80_values + cc->f80_count, &value, sizeof(value));
        v->imm = (int64_t)cc->f80_count;
        v->flags = BUSTER_TAPE_VALUE_WIDE_POOL;
        cc->f80_count += 1;
    }
}

// A __float128 value as an object: a constant written to a temporary of the frame (its halves, tape_cc_wide_write's).
static void tape_cc_f128_to_memory(TapeCC* cc, TapeValue* v)
{
    if (v->kind == TAPE_VALUE_IMM)
    {
        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
        TapeValue target = { .type = BUSTER_TAPE_T_FLOAT128, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        tape_cc_wide_write(cc, &target, v);
        *v = target;
    }
    tape_cc_ready(cc, v);
}

// movdqu xmm`reg`, the object `v`.
static void tape_cc_f128_load(TapeCC* cc, uint32_t reg, const TapeValue* v)
{
    tape_x_rm(cc, 0x6f | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F, reg, v, 0);
}

// xmm0, a helper's result, to a temporary of the frame, which `v` becomes.
static void tape_cc_f128_result(TapeCC* cc, TapeValue* v)
{
    const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
    *v = (TapeValue){ .type = BUSTER_TAPE_T_FLOAT128, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    tape_x_rm(cc, 0x7f | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F, 0, v, 0);
}

// Whether the operation's constants fold: not in the program's floating environment (tape_cc_fp_runtime).
static inline bool tape_cc_f128_folds(const TapeCC* cc, const TapeValue* a, const TapeValue* b)
{
    return a->kind == TAPE_VALUE_IMM && (b == NULL || b->kind == TAPE_VALUE_IMM) && !tape_cc_fp_runtime(cc);
}

// ---------------------------------------------------------------------------------------------------------------------
// Conversions.

// An integer constant of class `from` as the host's __float128 (every 64-bit integer is exact; a 128-bit one rounds
// once, as __floattitf does).
static TapeF128 tape_cc_f128_of_integer(const TapeCC* cc, const TapeValue* v, uint32_t from)
{
    typedef unsigned __int128 TapeU128;
    TapeF128 value = 0;
    if (tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128))
    {
        uint64_t low = 0;
        uint64_t high = 0;
        tape_cc_wide_halves(cc, v, &low, &high);
        const TapeU128 bits = ((TapeU128)high << 64) | low;
        value = from == TAPE_CLASS_I128 ? (TapeF128)(__int128)bits : (TapeF128)bits;
    }
    else
    {
        value = from == TAPE_CLASS_U64 ? (TapeF128)(uint64_t)v->imm : (TapeF128)v->imm;
    }
    return value;
}

// A constant's conversion to or from __float128 (tape_cc_convert_f128's), folded. A floating constant past the target
// integer's range (a NaN among them) leaves, as a narrower one's does.
static __attribute__((noinline, cold)) void tape_cc_f128_convert_constant(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    typedef unsigned __int128 TapeU128;
    if (to == TAPE_CLASS_F128)
    {
        TapeF128 value = 0;
        if (from == TAPE_CLASS_F80)
        {
            value = (TapeF128)tape_cc_f80_value(cc, v);
        }
        else if (tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT))
        {
            value = (TapeF128)tape_imm_double(v->imm);
        }
        else
        {
            value = tape_cc_f128_of_integer(cc, v, from);
        }
        tape_cc_f128_constant(cc, v, value);
    }
    else
    {
        const TapeF128 value = tape_cc_f128_value(cc, v);
        const TapeF128 limit = (TapeF128)0x1p127L;
        v->flags = 0;
        v->index = 0;
        if (to == TAPE_CLASS_F80)
        {
            v->imm = tape_cc_f80_constant(cc, (long double)value);
        }
        else if (to == TAPE_CLASS_F32)
        {
            v->imm = tape_double_imm((double)(float)value);
        }
        else if (to == TAPE_CLASS_F64)
        {
            v->imm = tape_double_imm((double)value);
        }
        else if (to == TAPE_CLASS_BOOL)
        {
            v->imm = value != 0;
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128))
        {
            const bool held = to == TAPE_CLASS_I128 ? (value >= -limit && value < limit) : (value > -1 && value < 2 * limit);
            if (!held)
            {
                tape_cc_bail(cc, "a floating constant out of an integer's range");
            }
            else
            {
                const TapeU128 bits = to == TAPE_CLASS_I128 ? (TapeU128)(__int128)value : (TapeU128)value;
                tape_cc_wide_constant(cc, v, (uint64_t)bits, (uint64_t)(bits >> 64));
            }
        }
        else
        {
            // Truncated toward zero through a 128-bit integer, then held to the target's range.
            const uint32_t bits = tape_class_sizes[to] * 8u;
            const bool is_signed = tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED);
            const bool near = value > -(TapeF128)0x1p64L && value < (TapeF128)0x1p64L;
            const __int128 whole = near ? (__int128)value : 0;
            const __int128 least = is_signed ? -((__int128)1 << (bits - 1u)) : 0;
            const __int128 most = is_signed ? ((__int128)1 << (bits - 1u)) - 1 : ((__int128)1 << bits) - 1;
            if (!near || whole < least || whole > most)
            {
                tape_cc_bail(cc, "a floating constant out of an integer's range");
            }
            else
            {
                v->imm = tape_imm_normalize(to, (int64_t)(uint64_t)whole);
            }
        }
        v->kind = TAPE_VALUE_IMM;
    }
    v->type = to_type;
}

// The value `v` of class `from` converted to `to` (`to_type`) where one of them is __float128 (tape_cc_convert_wide's
// first case). A constant folds; else libgcc's helper: an integer of 32 bits or fewer as an int (an unsigned int as
// one), a float or a double in xmm0, a long double in 16 bytes of the stack's arguments, a 128-bit integer in rdi:rsi;
// the results the same way back (a narrower integer's from an int's, a _Bool's from __netf2 against 0).
static void tape_cc_f128_convert_call(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type);
static void tape_cc_f128_to_flags(TapeCC* cc, TapeValue* v);
static __attribute__((noinline)) void tape_cc_convert_f128(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    if (v->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, v);
    }
    const uint32_t arithmetic = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) |
                                BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128);
    if (from == to)
    {
        v->type = to_type;
    }
    else if (!tape_class_in(from, arithmetic) || !tape_class_in(to, arithmetic))
    {
        tape_cc_bail(cc, "a conversion between __float128 and a type that isn't arithmetic");
    }
    else if (tape_cc_f128_folds(cc, v, NULL))
    {
        tape_cc_f128_convert_constant(cc, v, from, to, to_type);
    }
    else if (BUSTER_TAPE_STREAM)
    {
        tape_cc_bail(cc, "a __float128 conversion, which the typed stream doesn't carry");
    }
    else if (to == TAPE_CLASS_BOOL)
    {
        tape_cc_f128_to_flags(cc, v);
        tape_cc_flags_to_reg(cc, v);
        v->type = to_type;
    }
    else
    {
        tape_cc_f128_convert_call(cc, v, from, to, to_type);
    }
}

// tape_cc_convert_f128's helper call, for a value that isn't a constant.
static void tape_cc_f128_convert_call(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    const bool into = to == TAPE_CLASS_F128;
    const uint32_t other = into ? from : to;
    // The integer's helper by its class: int, unsigned, long, unsigned long, __int128, unsigned __int128 (a narrower
    // integer is an int's, as clang promotes it).
    const uint32_t rank = other == TAPE_CLASS_U32 ? 1u : (other == TAPE_CLASS_I64 ? 2u : (other == TAPE_CLASS_U64 ? 3u : (other == TAPE_CLASS_I128 ? 4u : (other == TAPE_CLASS_U128 ? 5u : 0u))));
    const bool floating = tape_class_in(other, BUSTER_TAPE_CLASSES_FLOAT) || other == TAPE_CLASS_F80;
    const uint32_t float_rank = other == TAPE_CLASS_F32 ? 0u : (other == TAPE_CLASS_F64 ? 1u : 2u);
    const uint32_t which = floating ? (into ? TAPE_TF_FROM_SF : TAPE_TF_TO_SF) + float_rank : (into ? TAPE_TF_FROM_SI : TAPE_TF_TO_SI) + rank;
    int32_t saves[32];
    // The operand as an object (a narrower integer as an int first; an integer in a register stays there, as an
    // expression's value: the saves keep it).
    if (into && tape_class_in(from, BUSTER_TAPE_CLASSES_NARROW))
    {
        // (An integer's conversion to an int is tape_cc_convert_narrow's alone: no way back here, the call graph's rule.)
        (void)tape_cc_convert_narrow(cc, v, from, BUSTER_TAPE_T_INT);
        from = TAPE_CLASS_I32;
    }
    if (into && tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_wide_to_frame(cc, v);
    }
    else if (into && tape_class_in(from, BUSTER_TAPE_CLASSES_GP))
    {
        tape_cc_to_reg(cc, v, from);
    }
    else if (into && from == TAPE_CLASS_F80)
    {
        tape_cc_f80_to_memory(cc, v);
    }
    else if (into && ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) == 0)
    {
        // A float or a double as an object, whose register is free again before the saves.
        tape_cc_to_xmm(cc, v, from);
        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, tape_x_store_ops[from], v->reg, TAPE_RBP, slot);
        cc->xmm_free |= 1u << v->reg;
        *v = (TapeValue){ .type = v->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    else if (!into)
    {
        tape_cc_f128_to_memory(cc, v);
    }
    tape_cc_ready(cc, v);
    const uint32_t live = tape_cc_wide_save(cc, saves);
    if (!into)
    {
        tape_cc_f128_load(cc, 0, v);
        tape_cc_release(cc, v);
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_wide_load_pair(cc, v, TAPE_RDI, TAPE_RSI);
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_GP))
    {
        tape_x_rr(cc, 0x8b | (tape_class_sizes[from] == 8u ? BUSTER_TAPE_X_W : 0u), TAPE_RDI, v->reg);
        cc->gp_free |= 1u << v->reg;
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
    }
    else if (from == TAPE_CLASS_F80)
    {
        // Its ten bytes to the stack's arguments, through the x87 stack.
        tape_x_rm(cc, 0xdb, 5, v, 0);
        tape_x_rb(cc, 0xdb, 7, TAPE_RSP, 0);
        tape_cc_release(cc, v);
        if (cc->out_args_max < 16u)
        {
            cc->out_args_max = 16u;
        }
    }
    else
    {
        tape_x_rm(cc, tape_x_load_ops[from], 0, v, 0);
        tape_cc_release(cc, v);
    }
    tape_cc_wide_call(cc, which);
    if (into)
    {
        tape_cc_f128_result(cc, v);
    }
    else if (to == TAPE_CLASS_F80)
    {
        tape_cc_f80_pop_temp(cc, v);
    }
    else if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
    {
        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, tape_x_store_ops[to], 0, TAPE_RBP, slot);
        *v = (TapeValue){ .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    else if (tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_wide_result(cc, v, to_type);
    }
    else
    {
        // An integer in rax (a narrower one an int's, whose low bytes it reads).
        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, slot);
        *v = (TapeValue){ .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    tape_cc_wide_call_end(cc, live, saves);
    v->type = to_type;
}

// ---------------------------------------------------------------------------------------------------------------------
// Conventions: one vector register while one of the eight is left, else 16 bytes of the stack's arguments aligned to 16.

// A parameter from its register to 16 bytes of the frame, or where the caller put it.
static __attribute__((noinline)) void tape_cc_f128_parameter(TapeCC* cc, TapeValue* binding, uint32_t* xmm, uint32_t* stack)
{
    if (*xmm < 8u)
    {
        cc->locals = (int32_t)(((uint32_t)cc->locals + 16u + 15u) & ~15u);
        binding->disp = -cc->locals;
        tape_x_rb(cc, 0x7f | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F, *xmm, TAPE_RBP, binding->disp);
        *xmm += 1u;
    }
    else
    {
        *stack = (*stack + 15u) & ~15u;
        binding->disp = (int32_t)*stack;
        *stack += 16u;
    }
}

// An argument for a __float128 parameter (or one past a prototype's that is one): converted from the arithmetic class
// `from` and placed as a vector of 16 bytes is (tape_cc_call_general's loops move it). False where `from` isn't one.
static __attribute__((noinline)) bool tape_cc_f128_argument(TapeCC* cc, TapeValue* v, uint32_t from, TapeArg* place, uint32_t* xmm_used, uint32_t* stack_used)
{
    const uint32_t arithmetic = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) |
                                BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128);
    const bool taken = tape_class_in(from, arithmetic);
    if (taken)
    {
        tape_cc_convert_f128(cc, v, from, TAPE_CLASS_F128, BUSTER_TAPE_T_FLOAT128);
        tape_cc_f128_to_memory(cc, v);
        if (*xmm_used < 8u)
        {
            place->where = TAPE_ARG_VECTOR;
            place->reg = (uint8_t)*xmm_used;
            *xmm_used += 1u;
        }
        else
        {
            place->where = TAPE_ARG_RECORD_STACK;
            *stack_used = (*stack_used + 15u) & ~15u;
            place->stack = *stack_used;
            *stack_used += 16u;
        }
    }
    return taken;
}

// A return's value `v` of class `from` as the function's __float128 result, in xmm0.
static __attribute__((noinline)) void tape_cc_f128_return(TapeCC* cc, TapeValue* v, uint32_t from)
{
    tape_cc_convert_f128(cc, v, from, TAPE_CLASS_F128, BUSTER_TAPE_T_FLOAT128);
    if (cc->bail == NULL)
    {
        tape_cc_f128_to_memory(cc, v);
        tape_cc_f128_load(cc, 0, v);
        tape_cc_release(cc, v);
    }
}

// va_arg(ap, __float128): from the register save area while a vector register is left there (its whole 16 bytes), else
// from the overflow area aligned to 16; either way the object it is in (the save area's, or the stack's), whose address
// is the value's.
static __attribute__((noinline, cold)) void tape_cc_f128_va_arg(TapeCC* cc, TapeValue* ap)
{
    tape_cc_to_reg(cc, ap, TAPE_CLASS_PTR);
    const uint32_t list = ap->reg;
    const uint32_t reg = tape_cc_gp_alloc(cc);
    tape_x_rb(cc, 0x8b, TAPE_R11, list, 4);
    tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_R11, 176 - 16, false);
    const uint32_t overflow = tape_cc_jump_if(cc, TAPE_CC_A, 0);
    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, list, 16);
    tape_x_rr(cc, 0x01 | BUSTER_TAPE_X_W, TAPE_R11, reg);
    const TapeValue counter = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IND, .reg = (uint8_t)list, .disp = 4 };
    tape_x_alu_mi(cc, TAPE_ALU_ADD, &counter, 16, 4);
    const uint32_t done = tape_cc_jump(cc, 0);
    tape_cc_patch_chain(cc, overflow, tape_cc_here(cc));
    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, list, 8);
    tape_x_alu_ri(cc, TAPE_ALU_ADD, reg, 15, true);
    tape_x_alu_ri(cc, TAPE_ALU_AND, reg, -16, true);
    tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, reg, 16);
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, list, 8);
    tape_cc_patch_chain(cc, done, tape_cc_here(cc));
    cc->gp_free |= 1u << list;
    *ap = (TapeValue){ .type = BUSTER_TAPE_T_FLOAT128, .kind = TAPE_VALUE_IND, .reg = (uint8_t)reg };
}

// ---------------------------------------------------------------------------------------------------------------------
// Operators.

// A helper's call on two __float128 objects `a` (xmm0) and `b` (xmm1), with the live registers saved; the caller stores
// its result before the returned mask goes to tape_cc_wide_call_end.
static uint32_t tape_cc_f128_call_two(TapeCC* cc, uint32_t which, TapeValue* a, TapeValue* b, int32_t* saves)
{
    tape_cc_f128_to_memory(cc, a);
    tape_cc_f128_to_memory(cc, b);
    tape_cc_ready(cc, a);
    tape_cc_ready(cc, b);
    const uint32_t live = tape_cc_wide_save(cc, saves);
    tape_cc_f128_load(cc, 0, a);
    tape_cc_f128_load(cc, 1, b);
    tape_cc_release(cc, a);
    tape_cc_release(cc, b);
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
    tape_cc_wide_call(cc, which);
    return live;
}

// `v`, a __float128 that isn't a constant, as the condition "it isn't zero": __netf2 against 0, whose result is tested.
static __attribute__((noinline)) void tape_cc_f128_to_flags(TapeCC* cc, TapeValue* v)
{
    if (v->kind == TAPE_VALUE_IMM)
    {
        const bool truth = tape_cc_f128_value(cc, v) != 0;
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = (uint8_t)(truth ? BUSTER_TAPE_CC_TRUE : BUSTER_TAPE_CC_FALSE);
    }
    else
    {
        TapeValue zero = { 0 };
        tape_cc_f128_constant(cc, &zero, 0);
        int32_t saves[32];
        const uint32_t live = tape_cc_f128_call_two(cc, TAPE_TF_NE, v, &zero, saves);
        tape_x_rr(cc, 0x85, TAPE_RAX, TAPE_RAX);
        tape_cc_wide_call_end(cc, live, saves);
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = TAPE_CC_NE;
    }
    v->index = 0;
    v->flags = 0;
    v->imm = 0;
    v->true_list = 0;
    v->false_list = 0;
    v->type = BUSTER_TAPE_T_INT;
}

// -x of a __float128: its sign flipped, in a copy (clang's xor of the sign bit). +x is x.
static __attribute__((noinline)) void tape_cc_f128_negate(TapeCC* cc, TapeValue* v)
{
    if (v->kind == TAPE_VALUE_IMM)
    {
        tape_cc_f128_constant(cc, v, -tape_cc_f128_value(cc, v));
    }
    else
    {
        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
        TapeValue copy = { .type = BUSTER_TAPE_T_FLOAT128, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        tape_cc_copy_record(cc, &copy, v, 16);
        tape_cc_release(cc, v);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        TapeValue sign = copy;
        sign.disp += 15;
        sign.type = BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR);
        tape_x_alu_mi(cc, TAPE_ALU_XOR, &sign, -128, 1);
        *v = copy;
    }
}

// a op b where either operand is a __float128 (tape_cc_binary's), both converted to it: the four operators and the six
// comparisons. Two constants fold, else libgcc's helper; a comparison's result is the flags of a test of the helper's
// int against 0 (__lttf2 < 0, __eqtf2 == 0, ...: unordered operands make each false but !=).
static __attribute__((noinline)) void tape_cc_binary_f128(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb)
{
    const bool compare = token >= TAPE_LT && token <= TAPE_NE;
    const bool arithmetic = token == TAPE_PLUS || token == TAPE_MINUS || token == TAPE_STAR || token == TAPE_SLASH;
    const uint32_t operands = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) |
                              BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128);
    if (!(compare || arithmetic) || !tape_class_in(ca, operands) || !tape_class_in(cb, operands))
    {
        tape_cc_bail(cc, "an operator on __float128 that the path doesn't make");
    }
    else
    {
        if (ca != TAPE_CLASS_F128)
        {
            tape_cc_convert_f128(cc, a, ca, TAPE_CLASS_F128, BUSTER_TAPE_T_FLOAT128);
        }
        if (cb != TAPE_CLASS_F128)
        {
            tape_cc_convert_f128(cc, b, cb, TAPE_CLASS_F128, BUSTER_TAPE_T_FLOAT128);
        }
        if (cc->bail == NULL && tape_cc_f128_folds(cc, a, b))
        {
            const TapeF128 x = tape_cc_f128_value(cc, a);
            const TapeF128 y = tape_cc_f128_value(cc, b);
            if (compare)
            {
                const bool truth = token == TAPE_LT ? x < y : token == TAPE_GT ? x > y : token == TAPE_LE ? x <= y : token == TAPE_GE ? x >= y : token == TAPE_EQ ? x == y : x != y;
                *a = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = truth };
            }
            else
            {
                tape_cc_f128_constant(cc, a, token == TAPE_PLUS ? x + y : token == TAPE_MINUS ? x - y : token == TAPE_STAR ? x * y : x / y);
            }
        }
        else if (cc->bail != NULL || BUSTER_TAPE_STREAM)
        {
            tape_cc_bail(cc, "a __float128 operation, which the typed stream doesn't carry");
        }
        else if (compare)
        {
            static const uint8_t conditions[6] = { TAPE_CC_L, TAPE_CC_G, TAPE_CC_LE, TAPE_CC_GE, TAPE_CC_E, TAPE_CC_NE };
            int32_t saves[32];
            const uint32_t live = tape_cc_f128_call_two(cc, TAPE_TF_LT + (token - TAPE_LT), a, b, saves);
            tape_x_rr(cc, 0x85, TAPE_RAX, TAPE_RAX);
            tape_cc_wide_call_end(cc, live, saves);
            *a = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_FLAGS, .reg = conditions[token - TAPE_LT] };
        }
        else
        {
            const uint32_t which = token == TAPE_PLUS ? TAPE_TF_ADD : token == TAPE_MINUS ? TAPE_TF_SUB : token == TAPE_STAR ? TAPE_TF_MUL : TAPE_TF_DIV;
            int32_t saves[32];
            const uint32_t live = tape_cc_f128_call_two(cc, which, a, b, saves);
            tape_cc_f128_result(cc, a);
            tape_cc_wide_call_end(cc, live, saves);
        }
    }
}

#endif
