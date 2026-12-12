// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's 128-bit integers across calls, and the operations a register pair doesn't make in a few
// instructions (#4246, #4243's step 2). Included by c_tape_expr.c after the call's places (TapeArg); c_tape_values.c
// keeps the rest of the type (constants, stores, sums, products, comparisons, shifts by a constant) and comes here
// for a division and a shift by a count known at run time.
//
// Layout:
//   tape_cc_wide_parameter, tape_cc_wide_argument     a parameter from its registers or the stack, an argument to them
//   tape_cc_wide_result, tape_cc_wide_return          a call's result from rax:rdx, a return's value into them
//   tape_cc_wide_postfix                              x++ and x-- whose old value is used
//   tape_cc_wide_save, tape_cc_wide_call, _call_end   a call of one of libgcc's helpers, the live registers kept
//   tape_cc_wide_divide                               / and %: __divti3, __udivti3, __modti3, __umodti3
//   tape_cc_wide_convert_float                        to and from the floating types: __floattisf ... __fixunsxfti
//   tape_cc_wide_shift_variable                       << and >> by a count known at run time
//
// The System V ABI's __int128 is INTEGER in both its eightbytes: two general registers, the low half first, while two
// are left, else 16 bytes of the stack's arguments aligned to 16, the registers that were left staying for the
// arguments after it (clang's and GCC's rule); va_arg takes it as such a record (tape_cc_va_arg_record). A result
// comes back in rax (the low half) and rdx. A value is an object of 16 bytes wherever it crosses a call, as a long
// double's is (c_tape_f80.c): a register or a constant that stands for its extension is written to a temporary of the
// frame first (tape_cc_wide_to_memory).

#ifndef BUSTER_C_TAPE_I128_C
#define BUSTER_C_TAPE_I128_C

// ---------------------------------------------------------------------------------------------------------------------
// Conventions.

// A parameter of 128 bits: from the next two argument registers to 16 bytes of the frame, or where the caller put it
// on the stack. `gp` and `stack` are the parameters' counts so far (tape_cc_parameters').
static __attribute__((noinline)) void tape_cc_wide_parameter(TapeCC* cc, TapeValue* binding, uint32_t* gp, uint32_t* stack)
{
    if (*gp + 2u <= 6u)
    {
        cc->locals = (int32_t)(((uint32_t)cc->locals + 16u + 15u) & ~15u);
        binding->disp = -cc->locals;
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[*gp], TAPE_RBP, binding->disp);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[*gp + 1u], TAPE_RBP, binding->disp + 8);
        *gp += 2u;
    }
    else
    {
        *stack = (*stack + 15u) & ~15u;
        binding->disp = (int32_t)*stack;
        *stack += 16u;
    }
}

// An argument for a parameter of 128 bits (or one past a prototype's that is one): converted from the integer class
// `from` to the parameter's type and placed as a record of two INTEGER eightbytes would be (tape_cc_call_general's
// loops move it). False where `from` isn't an integer's.
static __attribute__((noinline)) bool tape_cc_wide_argument(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to_type, TapeArg* place, uint32_t* gp_used, uint32_t* stack_used)
{
    const bool integer = tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128);
    if (integer)
    {
        tape_cc_convert(cc, v, from, to_type);
        tape_cc_wide_to_memory(cc, v);
        if (*gp_used + 2u <= 6u)
        {
            place->where = TAPE_ARG_RECORD_REGS;
            place->reg_classes = 0;
            place->reg = tape_arg_gp_regs[*gp_used];
            place->reg2 = tape_arg_gp_regs[*gp_used + 1u];
            *gp_used += 2u;
        }
        else
        {
            place->where = TAPE_ARG_RECORD_STACK;
            *stack_used = (*stack_used + 15u) & ~15u;
            place->stack = *stack_used;
            *stack_used += 16u;
        }
    }
    return integer;
}

// An argument for a _BitInt's parameter past 64 bits (#4252), its value an __int128's (tape_cc_bitint_argument): in the
// next two registers where they are left, as an __int128's, else on the stack aligned to the _BitInt's own 8 bytes
// (an __int128 is aligned to 16 there), as clang places it.
static __attribute__((noinline, cold)) void tape_cc_bitint_wide_place(TapeCC* cc, TapeValue* v, TapeArg* place, uint32_t* gp_used, uint32_t* stack_used)
{
    tape_cc_wide_to_memory(cc, v);
    if (*gp_used + 2u <= 6u)
    {
        place->where = TAPE_ARG_RECORD_REGS;
        place->reg_classes = 0;
        place->reg = tape_arg_gp_regs[*gp_used];
        place->reg2 = tape_arg_gp_regs[*gp_used + 1u];
        *gp_used += 2u;
    }
    else
    {
        place->where = TAPE_ARG_RECORD_STACK;
        *stack_used = (*stack_used + 7u) & ~7u;
        place->stack = *stack_used;
        *stack_used += 16u;
    }
}

// A call's result of 128 bits: rax and rdx to a temporary of the frame, which is the value.
static __attribute__((noinline)) void tape_cc_wide_result(TapeCC* cc, TapeValue* callee, uint32_t result_type)
{
    const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, slot);
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_RBP, slot + 8);
    *callee = (TapeValue){ .type = result_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
}

// A return's value `v`, of the integer class `from`, as the function's 128-bit result: its halves into rax and rdx (the
// high half through r11 first, so that neither load loses the other's base).
static __attribute__((noinline)) void tape_cc_wide_return(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t result_type)
{
    if (!tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_bail(cc, "a return of a type the path doesn't return");
    }
    else
    {
        tape_cc_convert(cc, v, from, result_type);
        tape_cc_wide_to_memory(cc, v);
        tape_cc_ready(cc, v);
        tape_cc_wide_half_load(cc, TAPE_R11, v, true);
        tape_cc_wide_half_load(cc, TAPE_RAX, v, false);
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_R11);
        tape_cc_release(cc, v);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Operations.

// A 128-bit object's postfix ++ or -- whose value is used (tape_cc_incdec_other): the old value copied to a temporary of
// the frame, which is the result; the sum, made from another copy, stored back.
static void tape_cc_wide_postfix(TapeCC* cc, uint32_t token)
{
    TapeValue* const place = cc->vtop;
    TapeValue* const old = cc->vtop + 1;
    TapeValue* const sum = cc->vtop + 2;
    TapeValue* const one = cc->vtop + 3;
    const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
    *old = (TapeValue){ .type = place->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    tape_cc_copy_record(cc, old, place, 16);
    *sum = *old;
    *one = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = 1 };
    cc->vtop = one;
    tape_cc_binary(cc, token == TAPE_INC ? TAPE_PLUS : TAPE_MINUS, sum, one);
    cc->vtop = sum;
    tape_cc_store(cc, place, sum);
    tape_cc_release(cc, place);
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
    *place = *old;
    cc->vtop = place;
}

// The 128-bit operand `v` as an object of the frame or of the unit (a LOCAL with rbp for a base, or a GLOBAL), whose
// loads need no register an argument takes.
static void tape_cc_wide_to_frame(TapeCC* cc, TapeValue* v)
{
    tape_cc_wide_to_memory(cc, v);
    if (!((v->kind == TAPE_VALUE_LOCAL && v->reg == TAPE_RBP) || v->kind == TAPE_VALUE_GLOBAL))
    {
        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
        TapeValue copy = { .type = v->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        tape_cc_copy_record(cc, &copy, v, 16);
        tape_cc_release(cc, v);
        *v = copy;
    }
}

// libgcc's helpers, as clang calls them at -O0 (and the full pipeline does, c_check_program_lower.c): the 128-bit
// integers' and __float128's.
enum
{
    TAPE_WIDE_DIVTI3,
    TAPE_WIDE_UDIVTI3,
    TAPE_WIDE_MODTI3,
    TAPE_WIDE_UMODTI3,
    TAPE_WIDE_FLOATTISF,       // from 128 bits to a float (by 2: unsigned; by 4: double, long double)
    TAPE_WIDE_FLOATUNTISF,
    TAPE_WIDE_FLOATTIDF,
    TAPE_WIDE_FLOATUNTIDF,
    TAPE_WIDE_FLOATTIXF,
    TAPE_WIDE_FLOATUNTIXF,
    TAPE_WIDE_FIXSFTI,         // from a float to 128 bits, in the same order
    TAPE_WIDE_FIXUNSSFTI,
    TAPE_WIDE_FIXDFTI,
    TAPE_WIDE_FIXUNSDFTI,
    TAPE_WIDE_FIXXFTI,
    TAPE_WIDE_FIXUNSXFTI,
    // __float128's (c_tape_f128.c): the operators', the comparisons' (in tokens' order: < > <= >= == !=), from the
    // floating types and to them, from the integers and to them (int, unsigned, long, unsigned long, __int128 and its
    // unsigned type).
    TAPE_TF_ADD,
    TAPE_TF_SUB,
    TAPE_TF_MUL,
    TAPE_TF_DIV,
    TAPE_TF_LT,
    TAPE_TF_GT,
    TAPE_TF_LE,
    TAPE_TF_GE,
    TAPE_TF_EQ,
    TAPE_TF_NE,
    TAPE_TF_FROM_SF,
    TAPE_TF_FROM_DF,
    TAPE_TF_FROM_XF,
    TAPE_TF_TO_SF,
    TAPE_TF_TO_DF,
    TAPE_TF_TO_XF,
    TAPE_TF_FROM_SI,
    TAPE_TF_FROM_USI,
    TAPE_TF_FROM_DI,
    TAPE_TF_FROM_UDI,
    TAPE_TF_FROM_TI,
    TAPE_TF_FROM_UTI,
    TAPE_TF_TO_SI,
    TAPE_TF_TO_USI,
    TAPE_TF_TO_DI,
    TAPE_TF_TO_UDI,
    TAPE_TF_TO_TI,
    TAPE_TF_TO_UTI,
    TAPE_TLS_GET_ADDR, // a thread-local's address under -fPIC (#4702, tape_cc_tls_address), libc's rather than libgcc's
    TAPE_WIDE_HELPERS
};

_Static_assert(TAPE_WIDE_HELPERS <= sizeof(((TapeCC*)0)->wide_helpers) / sizeof(uint32_t), "a symbol for each helper");

// The general registers the expression's values hold and its vector ones, saved to the frame before a helper's call:
// the saved ones, the general registers' bits and the vector ones' above them, for tape_cc_wide_call_end. (`saves` has a
// slot for each of the 16 registers of either kind.)
static uint32_t tape_cc_wide_save(TapeCC* cc, int32_t* saves)
{
    const uint32_t live_gp = ~cc->gp_free & BUSTER_TAPE_GP_TEMPS;
    const uint32_t live_xmm = ~cc->xmm_free & BUSTER_TAPE_XMM_TEMPS;
    for (uint32_t mask = live_gp; mask != 0; mask &= mask - 1u)
    {
        const uint32_t reg = (uint32_t)__builtin_ctz(mask);
        saves[reg] = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_RBP, saves[reg]);
    }
    for (uint32_t mask = live_xmm; mask != 0; mask &= mask - 1u)
    {
        const uint32_t reg = (uint32_t)__builtin_ctz(mask);
        saves[16u + reg] = tape_cc_temp_slot(cc, 16, 16);
        tape_x_rb(cc, 0x29 | BUSTER_TAPE_X_0F, reg, TAPE_RBP, saves[16u + reg]);
    }
    return live_gp | (live_xmm << 16);
}

// A call of libgcc's helper `which` (TAPE_WIDE_*), its arguments in their registers: the external function's symbol,
// made at the unit's first call of it. The caller stores the result before tape_cc_wide_call_end reloads what
// tape_cc_wide_save kept (rax and rdx, the result's, among them).
static void tape_cc_wide_call(TapeCC* cc, uint32_t which)
{
    static const char* const names[TAPE_WIDE_HELPERS] = {
        "__divti3", "__udivti3", "__modti3", "__umodti3", "__floattisf", "__floatuntisf", "__floattidf", "__floatuntidf",
        "__floattixf", "__floatuntixf", "__fixsfti", "__fixunssfti", "__fixdfti", "__fixunsdfti", "__fixxfti", "__fixunsxfti",
        "__addtf3", "__subtf3", "__multf3", "__divtf3", "__lttf2", "__gttf2", "__letf2", "__getf2", "__eqtf2", "__netf2",
        "__extendsftf2", "__extenddftf2", "__extendxftf2", "__trunctfsf2", "__trunctfdf2", "__trunctfxf2",
        "__floatsitf", "__floatunsitf", "__floatditf", "__floatunditf", "__floattitf", "__floatuntitf",
        "__fixtfsi", "__fixunstfsi", "__fixtfdi", "__fixunstfdi", "__fixtfti", "__fixunstfti", "__tls_get_addr",
    };
    uint32_t sym = cc->wide_helpers[which];
    if (sym == 0)
    {
        sym = tape_object_symbol(cc->compiled, 0, 0, BUSTER_TAPE_SYM_FUNCTION);
        if (sym == 0)
        {
            tape_cc_bail(cc, "the symbol table is full");
        }
        else
        {
            cc->compiled->syms[sym].name = tape_object_name(cc->compiled, names[which], (uint32_t)strlen(names[which]));
            cc->wide_helpers[which] = sym;
            cc->wide_helper_count += 1;
        }
    }
    uint8_t* const p = cc->cp;
    p[0] = 0xe8;
    memset(p + 1, 0, 4);
    cc->cp = p + 5;
    if (cc->dead == 0 && sym != 0)
    {
        tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, (uint64_t)(p + 1 - cc->text), sym, -4, R_X86_64_PLT32);
    }
}

// The registers tape_cc_wide_call saved, `live`, loaded back.
static void tape_cc_wide_call_end(TapeCC* cc, uint32_t live, const int32_t* saves)
{
    for (uint32_t mask = live & 0xffffu; mask != 0; mask &= mask - 1u)
    {
        const uint32_t reg = (uint32_t)__builtin_ctz(mask);
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, TAPE_RBP, saves[reg]);
    }
    for (uint32_t mask = live >> 16; mask != 0; mask &= mask - 1u)
    {
        const uint32_t reg = (uint32_t)__builtin_ctz(mask);
        tape_x_rb(cc, 0x28 | BUSTER_TAPE_X_0F, reg, TAPE_RBP, saves[16u + reg]);
    }
}

// The 128-bit operand `v` (an object, tape_cc_wide_to_frame's) into `low` and `high`.
static void tape_cc_wide_load_pair(TapeCC* cc, const TapeValue* v, uint32_t low, uint32_t high)
{
    TapeValue upper = *v;
    upper.disp += 8;
    tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, low, v, 0);
    tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, high, &upper, 0);
}

// a / b or a % b of 128-bit operands of class `cls` (both converted to it, neither a constant pair): clang's call of
// libgcc's helper, a in rdi:rsi and b in rdx:rcx, the result in rax:rdx, which becomes a temporary of the frame.
static __attribute__((noinline)) void tape_cc_wide_divide(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t cls, uint32_t type)
{
    if (BUSTER_TAPE_STREAM)
    {
        tape_cc_bail(cc, "a 128-bit division, which the typed stream doesn't carry");
    }
    else if (b->kind == TAPE_VALUE_IMM && (b->flags & BUSTER_TAPE_VALUE_WIDE_POOL) == 0 && b->imm == 0 && tape_cc_diagnosed(cc))
    {
        // -Wdivision-by-zero's (#3820).
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_DIVISION_BY_ZERO, "a division or a remainder by a constant zero");
    }
    else
    {
        tape_cc_wide_to_frame(cc, a);
        tape_cc_wide_to_frame(cc, b);
        int32_t saves[32];
        const uint32_t live = tape_cc_wide_save(cc, saves);
        tape_cc_wide_load_pair(cc, a, TAPE_RDI, TAPE_RSI);
        tape_cc_wide_load_pair(cc, b, TAPE_RDX, TAPE_RCX);
        tape_cc_wide_call(cc, (token == TAPE_PERCENT ? TAPE_WIDE_MODTI3 : TAPE_WIDE_DIVTI3) + (cls == TAPE_CLASS_U128 ? 1u : 0u));
        tape_cc_wide_result(cc, a, type);
        tape_cc_wide_call_end(cc, live, saves);
    }
}

// A constant's conversion between a 128-bit integer and a floating type (tape_cc_wide_convert_float's), folded with
// the host's, which rounds once to the target as the helpers do. A floating constant whose integer part the target
// doesn't hold (a NaN among them) leaves, as a narrower integer's does (tape_cc_convert_float).
static __attribute__((noinline, cold)) void tape_cc_wide_convert_constant(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    typedef unsigned __int128 TapeU128;
    if (tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128))
    {
        const long double value = from == TAPE_CLASS_F80 ? tape_cc_f80_value(cc, v) : (long double)tape_imm_double(v->imm);
        const long double limit = 0x1p127L;
        const bool held = to == TAPE_CLASS_I128 ? (value >= -limit && value < limit) : (value > -1.0L && value < 2.0L * limit);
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
        uint64_t low = 0;
        uint64_t high = 0;
        tape_cc_wide_halves(cc, v, &low, &high);
        const TapeU128 bits = ((TapeU128)high << 64) | low;
        const bool is_signed = from == TAPE_CLASS_I128;
        v->flags = 0;
        if (to == TAPE_CLASS_F80)
        {
            v->imm = tape_cc_f80_constant(cc, is_signed ? (long double)(__int128)bits : (long double)bits);
        }
        else if (to == TAPE_CLASS_F32)
        {
            v->imm = tape_double_imm((double)(is_signed ? (float)(__int128)bits : (float)bits));
        }
        else
        {
            v->imm = tape_double_imm(is_signed ? (double)(__int128)bits : (double)bits);
        }
    }
    v->type = to_type;
}

// The value `v` of class `from` converted to `to` (`to_type`) where one is a 128-bit integer and the other a floating
// type: libgcc's helper's call (#4246). The integer goes in rdi:rsi and comes back in rax:rdx; a float or a double in
// xmm0 both ways; a long double in 16 bytes of the stack's arguments, and back on the x87 stack. The result is a
// temporary of the frame.
static void tape_cc_wide_convert_call(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type);
static __attribute__((noinline)) void tape_cc_wide_convert_float(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    if (v->kind == TAPE_VALUE_IMM && !tape_cc_fp_runtime(cc))
    {
        tape_cc_wide_convert_constant(cc, v, from, to, to_type);
    }
    else if (BUSTER_TAPE_STREAM)
    {
        tape_cc_bail(cc, "a conversion between a 128-bit integer and a floating type, which the typed stream doesn't carry");
    }
    else
    {
        tape_cc_wide_convert_call(cc, v, from, to, to_type);
    }
}

// tape_cc_wide_convert_float's call of the helper, for a value that isn't a constant.
static void tape_cc_wide_convert_call(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    const bool to_wide = tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128);
    const uint32_t floating = to_wide ? from : to;
    const uint32_t wide = to_wide ? to : from;
    const uint32_t rank = floating == TAPE_CLASS_F32 ? 0u : (floating == TAPE_CLASS_F64 ? 2u : 4u);
    const uint32_t which = (to_wide ? TAPE_WIDE_FIXSFTI : TAPE_WIDE_FLOATTISF) + rank + (wide == TAPE_CLASS_U128 ? 1u : 0u);
    int32_t saves[32];
    // The operand as an object first, so that no register of its own is live past the saves but an address's.
    if (!to_wide)
    {
        tape_cc_wide_to_frame(cc, v);
    }
    else if (floating == TAPE_CLASS_F80)
    {
        tape_cc_f80_to_memory(cc, v);
    }
    else if (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) == 0)
    {
        tape_cc_to_xmm(cc, v, floating);
        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, tape_x_store_ops[floating], v->reg, TAPE_RBP, slot);
        cc->xmm_free |= 1u << v->reg;
        *v = (TapeValue){ .type = v->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    tape_cc_ready(cc, v);
    tape_cc_release(cc, v);
    const uint32_t live = tape_cc_wide_save(cc, saves);
    if (!to_wide)
    {
        tape_cc_wide_load_pair(cc, v, TAPE_RDI, TAPE_RSI);
    }
    else if (floating == TAPE_CLASS_F80)
    {
        // Its ten bytes to the stack's arguments, through the x87 stack.
        tape_x_rm(cc, 0xdb, 5, v, 0);
        tape_x_rb(cc, 0xdb, 7, TAPE_RSP, 0);
        if (cc->out_args_max < 16u)
        {
            cc->out_args_max = 16u;
        }
    }
    else
    {
        tape_x_rm(cc, tape_x_load_ops[floating], 0, v, 0);
    }
    tape_cc_wide_call(cc, which);
    if (to_wide)
    {
        tape_cc_wide_result(cc, v, to_type);
    }
    else if (floating == TAPE_CLASS_F80)
    {
        tape_cc_f80_pop_temp(cc, v);
        v->type = to_type;
    }
    else
    {
        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, tape_x_store_ops[floating], 0, TAPE_RBP, slot);
        *v = (TapeValue){ .type = to_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    tape_cc_wide_call_end(cc, live, saves);
}

// a << b or a >> b of a 128-bit `a` of class `cls` by a count `b` of the integer class `cb` known at run time (its low
// 7 bits; a count past 127 is undefined): the double shifts by cl move each half's bits, then a count of 64 or more
// takes the other half's (a test of cl's bit 6 and two cmovs, as clang's code at -O0 does).
static __attribute__((noinline)) void tape_cc_wide_shift_variable(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t cls, uint32_t cb)
{
    tape_cc_gp_evict(cc, TAPE_RCX);
    tape_cc_gp_take(cc, TAPE_RCX);
    if (tape_class_in(cb, BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_wide_to_memory(cc, b);
        tape_cc_ready(cc, b);
        tape_cc_wide_half_load(cc, TAPE_RCX, b, false);
        tape_cc_release(cc, b);
    }
    else
    {
        if (b->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, b);
        }
        tape_cc_load_into(cc, b, cb, TAPE_CLASS_U32, TAPE_RCX);
    }
    b->kind = TAPE_VALUE_VOID;
    tape_cc_wide_to_memory(cc, a);
    const uint32_t low = tape_cc_gp_alloc(cc);
    tape_cc_gp_take(cc, low);
    const uint32_t high = tape_cc_gp_alloc(cc);
    tape_cc_gp_take(cc, high);
    tape_cc_ready(cc, a);
    tape_cc_wide_half_load(cc, low, a, false);
    tape_cc_wide_half_load(cc, high, a, true);
    tape_cc_release(cc, a);
    if (token == TAPE_SHL)
    {
        // shld high, low, cl; shl low, cl; a count of 64 or more: high = low, low = 0.
        tape_x_rr(cc, 0xa5 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, low, high);
        tape_x_rr(cc, 0xd3 | BUSTER_TAPE_X_W, 4, low);
        tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
        tape_x_rr(cc, 0xf6, 0, TAPE_RCX);
        tape_x_imm8(cc, 64);
        tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, high, low);
        tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, low, TAPE_R11);
    }
    else
    {
        // shrd low, high, cl; then the high half's own shift, its sign's copies (or 0) in r11 for a count of 64 or
        // more: low = high, high = r11.
        const bool arithmetic = cls == TAPE_CLASS_I128;
        tape_x_rr(cc, 0xad | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, high, low);
        if (arithmetic)
        {
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, high);
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 7, TAPE_R11);
            tape_x_imm8(cc, 63);
        }
        else
        {
            tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
        }
        tape_x_rr(cc, 0xd3 | BUSTER_TAPE_X_W, arithmetic ? 7u : 5u, high);
        tape_x_rr(cc, 0xf6, 0, TAPE_RCX);
        tape_x_imm8(cc, 64);
        tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, low, high);
        tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, high, TAPE_R11);
    }
    const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, low, TAPE_RBP, slot);
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, high, TAPE_RBP, slot + 8);
    cc->gp_free |= (1u << low) | (1u << high) | (1u << TAPE_RCX);
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
    *a = (TapeValue){ .type = cls == TAPE_CLASS_U128 ? BUSTER_TAPE_T_UINT128 : BUSTER_TAPE_T_INT128, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
}

#endif
