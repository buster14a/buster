// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's long double (#3743): x87's 80-bit extended format in 16 bytes, as the System V ABI gives it
// on x86-64. Included by c_tape_values.c, whose operations come here from the branches that find a long double.
//
// Layout:
//   tape_cc_f80_constant, tape_cc_f80_value, tape_cc_f80_object    the constants' pool, a constant as an object
//   tape_cc_f80_literal                                            a literal's value, from its spelling
//   tape_cc_f80_push, tape_cc_f80_pop_temp                         a value onto the x87 stack, its top into the frame
//   tape_cc_convert_f80                                            conversions with the other arithmetic types
//   tape_cc_binary_f80, tape_cc_f80_negate, tape_cc_f80_to_flags   operators and conditions
//   tape_cc_f80_postfix, tape_cc_f80_bytes                         x++ and x--, a static object's bytes
//
// A long double value is an object in memory or a constant; none stays in a register. An operation pushes its
// operands on the x87 stack, computes there and pops the result into a temporary of the frame, so the stack is
// empty between operations: nothing is saved around a call, a branch or a spill, and the stack's eight places
// can't run out. A constant's 80 bits don't fit a value's 64, so they are in a pool of the generator's and the
// value holds their index; constants are computed with the host's own long double, which is the same format, and
// go to .rodata where code loads them.
//
// The instructions, each `op /digit` on a memory operand (tape_x_rm with the digit for a register):
//   DB /5 fld m80    DB /7 fstp m80   DD /0 fld m64    D9 /0 fld m32    DD /3 fstp m64   D9 /3 fstp m32
//   DF /0 fild m16   DB /0 fild m32   DF /5 fild m64   DF /7 fistp m64  D8 /0 fadd m32   D8 /4 fsub m32
//   D9 /7 fnstcw     D9 /5 fldcw
// and on the stack alone:
//   DE C1 faddp   DE E9 fsubp   DE C9 fmulp   DE F9 fdivp   (st1 = st1 op st0, popped)
//   D9 E0 fchs    D9 EE fldz    D9 E8 fld1    DF E9 fucomip st, st1    DD D8 fstp st0

#ifndef BUSTER_C_TAPE_F80_C
#define BUSTER_C_TAPE_F80_C

#define BUSTER_TAPE_F80_MAX (UINT32_C(1) << 20)

_Static_assert(sizeof(long double) == sizeof(TapeF80) && __LDBL_MANT_DIG__ == 64, "the host's long double is the x87 format the constants are folded in");

// ---------------------------------------------------------------------------------------------------------------------
// Constants.

// A long double constant's value. (The pool's first entry is zero, and no constant's index.)
static inline long double tape_cc_f80_value(const TapeCC* cc, const TapeValue* v)
{
    long double value;
    memcpy(&value, cc->f80_values + ((uint64_t)v->imm < cc->f80_count ? (uint64_t)v->imm : 0u), sizeof(value));
    return value;
}

// `value` as a long double constant's imm: its index in the pool.
static int64_t tape_cc_f80_constant(TapeCC* cc, long double value)
{
    uint32_t index = 0;
    if (cc->f80_count >= cc->f80_capacity)
    {
        tape_cc_bail(cc, "more long double constants than the path keeps");
    }
    else
    {
        // The ten bytes that are the value; the six after them are zero wherever a constant is written.
        index = cc->f80_count;
        memset(cc->f80_values + index, 0, sizeof(TapeF80));
        memcpy(cc->f80_values + index, &value, 10);
        cc->f80_count = index + 1u;
    }
    return (int64_t)index;
}

// A long double literal's constant: converted here, where it is compiled, from the spelling the front kept (it
// converts none: every unit's predefined macros spell the type's limits, at 90 to 190 K instructions each by
// strtold). A magnitude that rounds to zero or past the type's largest is clang's warning, and leaves the path.
static __attribute__((noinline)) int64_t tape_cc_f80_literal(TapeCC* cc, const TapeNumber* number)
{
    const Tape* const tape = cc->tape;
    long double value = 0;
    uint64_t significand = 0;
    uint16_t exponent = 0x7fffu;
    int range_error = 0;
    if (number->text < tape->string_count)
    {
        errno = 0;
        value = strtold((const char*)(tape->string_bytes + tape->strings[number->text].offset), NULL);
        range_error = errno;
        memcpy(&significand, &value, 8);
        memcpy(&exponent, (const uint8_t*)&value + 8, 2);
    }
    if ((range_error != 0 && significand == 0) || (exponent & 0x7fffu) == 0x7fffu)
    {
        tape_cc_bail(cc, "a long double constant out of the type's range");
    }
    return tape_cc_f80_constant(cc, value);
}

// An arithmetic constant of class `cls` as a long double, which holds every value of the other arithmetic types.
static long double tape_cc_imm_long_double(const TapeCC* cc, const TapeValue* v, uint32_t cls)
{
    long double value;
    if (cls == TAPE_CLASS_F80)
    {
        value = tape_cc_f80_value(cc, v);
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
    {
        value = (long double)tape_imm_double(v->imm);
    }
    else if (cls == TAPE_CLASS_U64)
    {
        value = (long double)(uint64_t)v->imm;
    }
    else
    {
        value = (long double)v->imm;
    }
    return value;
}

// The 16 bytes of a static object that the constant `v` initializes.
static void tape_cc_f80_bytes(const TapeCC* cc, const TapeValue* v, uint8_t* out)
{
    const long double value = tape_cc_f80_value(cc, v);
    memcpy(out, &value, 10);
    memset(out + 10, 0, 6);
}

// A long double constant as an object: 16 bytes of .rodata, or of the frame in code that isn't kept (which never
// runs, and must leave no bytes behind).
static TapeValue tape_cc_f80_object(TapeCC* cc, long double value)
{
    TapeValue object = { .type = BUSTER_TAPE_T_LDOUBLE, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP };
    uint64_t at = UINT64_MAX;
    if (cc->dead == 0)
    {
        at = tape_object_reserve(cc->compiled, TAPE_SECTION_RODATA, 16, 16);
        if (at > 0x7ffffff0u)
        {
            tape_cc_bail(cc, "a section is full");
            at = UINT64_MAX;
        }
    }
    if (at == UINT64_MAX)
    {
        object.disp = tape_cc_temp_slot(cc, 16, 16);
    }
    else
    {
        memcpy(cc->compiled->sections[TAPE_SECTION_RODATA].bytes + at, &value, 10);
        object = (TapeValue){ .type = BUSTER_TAPE_T_LDOUBLE, .kind = TAPE_VALUE_GLOBAL, .disp = (int32_t)at, .sym = cc->compiled->section_syms[TAPE_SECTION_RODATA] };
    }
    return object;
}

// A long double value as an object in memory: a constant becomes one.
static void tape_cc_f80_to_memory(TapeCC* cc, TapeValue* v)
{
    if (v->kind == TAPE_VALUE_IMM)
    {
        *v = tape_cc_f80_object(cc, tape_cc_f80_value(cc, v));
    }
    else
    {
        tape_cc_ready(cc, v);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The x87 stack.

static inline void tape_x_x87(TapeCC* cc, uint32_t first, uint32_t second)
{
    cc->cp[0] = (uint8_t)first;
    cc->cp[1] = (uint8_t)second;
    cc->cp += 2;
}

// The arithmetic value `v` of class `cls`, pushed on the x87 stack as a long double. The value is consumed: its
// registers are released and it holds nothing after. A condition whose jumps wait must have been made a value
// before anything was pushed (the callers' operators do that when they arrive).
static void tape_cc_f80_push(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    uint32_t from = cls;
    if (v->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, v);
        from = TAPE_CLASS_I32;
    }
    else if (__builtin_expect(cls == TAPE_CLASS_F128, 0))
    {
        // A __float128 as a long double first (__trunctfxf2, c_tape_f128.c).
        tape_cc_convert_f128(cc, v, cls, TAPE_CLASS_F80, BUSTER_TAPE_T_LDOUBLE);
        from = TAPE_CLASS_F80;
    }
    tape_cc_ready(cc, v);
    // (A home is no memory: fild reads an integer from memory alone, #3820.)
    const bool memory = ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0 && !(v->kind == TAPE_VALUE_LOCAL && BUSTER_TAPE_X_HOME(v) != 0);
    if (v->kind == TAPE_VALUE_IMM && tape_class_in(from, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80)))
    {
        const long double value = tape_cc_imm_long_double(cc, v, from);
        uint64_t significand;
        uint16_t exponent;
        memcpy(&significand, &value, 8);
        memcpy(&exponent, (const uint8_t*)&value + 8, 2);
        if (significand == 0 && exponent == 0)
        {
            tape_x_x87(cc, 0xd9, 0xee);
        }
        else if (significand == UINT64_C(0x8000000000000000) && exponent == 0x3fffu)
        {
            tape_x_x87(cc, 0xd9, 0xe8);
        }
        else
        {
            const TapeValue object = tape_cc_f80_object(cc, value);
            tape_x_rm(cc, 0xdb, 5, &object, 0);
        }
    }
    else if (from == TAPE_CLASS_F80 && memory)
    {
        tape_x_rm(cc, 0xdb, 5, v, 0);
        tape_cc_release(cc, v);
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT))
    {
        if (memory)
        {
            tape_x_rm(cc, from == TAPE_CLASS_F64 ? 0xddu : 0xd9u, 0, v, 0);
            tape_cc_release(cc, v);
        }
        else
        {
            // From its vector register through the frame: x87 loads from memory alone.
            tape_cc_to_xmm(cc, v, from);
            const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
            tape_x_rb(cc, tape_x_store_ops[from], v->reg, TAPE_RBP, slot);
            cc->xmm_free |= 1u << v->reg;
            tape_x_rb(cc, from == TAPE_CLASS_F64 ? 0xddu : 0xd9u, 0, TAPE_RBP, slot);
        }
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER))
    {
        if (memory && (from == TAPE_CLASS_I16 || from == TAPE_CLASS_I32 || from == TAPE_CLASS_I64))
        {
            // A signed object of a width fild reads.
            tape_x_rm(cc, from == TAPE_CLASS_I32 ? 0xdbu : 0xdfu, from == TAPE_CLASS_I64 ? 5u : 0u, v, 0);
            tape_cc_release(cc, v);
        }
        else
        {
            // As 64 signed bits through the frame. An unsigned 64-bit value with its top bit set reads as 2^64 too
            // few: 2^64 is added (as a float, which holds it), and the sum is exact in 64 bits of significand.
            const bool is_unsigned = from == TAPE_CLASS_U64;
            if (tape_class_sizes[from] < 8u)
            {
                (void)tape_cc_convert_narrow(cc, v, from, BUSTER_TAPE_T_LONG);
            }
            tape_cc_to_reg(cc, v, TAPE_CLASS_I64);
            const uint32_t reg = v->reg;
            const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
            if (is_unsigned)
            {
                tape_x_rr(cc, 0x85 | BUSTER_TAPE_X_W, reg, reg);
            }
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_RBP, slot);
            cc->gp_free |= 1u << reg;
            tape_x_rb(cc, 0xdf, 5, TAPE_RBP, slot);
            if (is_unsigned)
            {
                // (Neither the store nor fild changes the flags of the test.)
                const uint32_t positive = tape_cc_jump_if(cc, 9 /* NS */, 0);
                const TapeValue two64 = { .type = BUSTER_TAPE_T_FLOAT, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                tape_x_mov_mi(cc, &two64, 0x5f800000, 4);
                tape_x_rb(cc, 0xd8, 0, TAPE_RBP, slot);
                tape_cc_patch_chain(cc, positive, tape_cc_here(cc));
            }
        }
    }
    else
    {
        tape_cc_bail(cc, "a value the path can't make a long double of");
        tape_cc_release(cc, v);
        tape_x_x87(cc, 0xd9, 0xee);
    }
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
    v->kind = TAPE_VALUE_VOID;
    v->index = 0;
    v->flags = 0;
}

// The x87 stack's top popped into a temporary of the frame, which `v` becomes.
static void tape_cc_f80_pop_temp(TapeCC* cc, TapeValue* v)
{
    const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
    tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot);
    *v = (TapeValue){ .type = BUSTER_TAPE_T_LDOUBLE, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
}

// ---------------------------------------------------------------------------------------------------------------------
// Conditions.

// tape_cc_to_flags' last case: a long double object (not a constant) as the condition "it isn't zero", true for a
// NaN (not equal, or unordered); a 128-bit integer's (tape_cc_wide_to_flags); or a value of a class that is no
// condition, which leaves the path.
// (The object's own load, not tape_cc_f80_push: the conversions that push makes come here for a _Bool.)
static __attribute__((noinline)) void tape_cc_f80_to_flags(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    tape_cc_ready(cc, v);
    if (cls == TAPE_CLASS_F80 && ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
    {
        tape_x_x87(cc, 0xd9, 0xee);
        tape_x_rm(cc, 0xdb, 5, v, 0);
        tape_cc_release(cc, v);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        tape_x_x87(cc, 0xdf, 0xe9);
        tape_x_x87(cc, 0xdd, 0xd8);
        const uint32_t unordered = tape_cc_jump_if(cc, TAPE_CC_P, 0);
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = TAPE_CC_NE;
        v->index = 0;
        v->flags = 0;
        v->true_list = unordered;
        v->false_list = 0;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_wide_to_flags(cc, v);
    }
    else if (cls == TAPE_CLASS_F128)
    {
        tape_cc_f128_to_flags(cc, v);
    }
    else
    {
        tape_cc_bail(cc, "a condition of a type that isn't scalar");
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = BUSTER_TAPE_CC_FALSE;
        v->imm = 0;
    }
    v->type = BUSTER_TAPE_T_INT;
}

// ---------------------------------------------------------------------------------------------------------------------
// Conversions.

// The value converted to `to_type` where its class `from` or the type's class `to` is long double, and not both.
static __attribute__((noinline)) void tape_cc_convert_f80(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    if (to == TAPE_CLASS_F80)
    {
        if (!tape_class_in(from, BUSTER_TAPE_CLASSES_ARITHMETIC))
        {
            tape_cc_bail(cc, "a conversion to long double of a value that isn't arithmetic");
        }
        else if (v->kind == TAPE_VALUE_IMM)
        {
            // (Exact, it folds in the program's environment too; in __builtin_constant_p's argument there, clang's code
            // for it is a constrained extension, TapeCC.fp_folded.)
            v->imm = tape_cc_f80_constant(cc, tape_cc_imm_long_double(cc, v, from));
            v->flags = 0;
            cc->fp_folded |= (uint32_t)(cc->fp_query != 0);
        }
        else
        {
            tape_cc_f80_push(cc, v, from);
            tape_cc_f80_pop_temp(cc, v);
        }
    }
    else if (!tape_class_in(to, BUSTER_TAPE_CLASSES_ARITHMETIC))
    {
        tape_cc_bail(cc, "a conversion of a long double to a type that isn't arithmetic");
    }
    else if (__builtin_expect(cc->fp_query != 0, 0) && v->kind == TAPE_VALUE_IMM)
    {
        // (__builtin_constant_p's argument in the program's environment, #4248: clang folds an exact conversion.)
        tape_cc_bail(cc, "a long double constant's conversion in __builtin_constant_p's argument under FENV_ACCESS or strict exceptions");
    }
    else if (v->kind == TAPE_VALUE_IMM && !tape_cc_fp_runtime(cc))
    {
        // (In the program's environment the conversion is its code, below; to a long double it is exact.)
        const long double value = tape_cc_f80_value(cc, v);
        if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
        {
            // One rounding, as the conversion's instruction makes.
            v->imm = tape_double_imm(to == TAPE_CLASS_F32 ? (double)(float)value : (double)value);
        }
        else if (to == TAPE_CLASS_BOOL)
        {
            v->imm = value != 0;
        }
        else
        {
            // Past the target's range (and a NaN): nothing the host's own conversion below is defined for
            // (#4297), and a narrower type's runtime store takes its indefinite value there (#4920), which
            // truncating the host conversion would not reproduce. In range the host conversion is exact.
            long double lo = -9223372036854775809.0L;
            long double hi = 9223372036854775808.0L;
            if (to == TAPE_CLASS_U64 || to == TAPE_CLASS_PTR)
            {
                lo = -1.0L;
                hi = 18446744073709551616.0L;
            }
            else if (to == TAPE_CLASS_U32)
            {
                lo = -1.0L;
                hi = 4294967296.0L;
            }
            else if (to == TAPE_CLASS_U16)
            {
                lo = -1.0L;
                hi = 65536.0L;
            }
            else if (to == TAPE_CLASS_U8)
            {
                lo = -1.0L;
                hi = 256.0L;
            }
            else if (to == TAPE_CLASS_I32)
            {
                lo = -2147483649.0L;
                hi = 2147483648.0L;
            }
            else if (to == TAPE_CLASS_I16)
            {
                lo = -32769.0L;
                hi = 32768.0L;
            }
            else if (to == TAPE_CLASS_I8)
            {
                lo = -129.0L;
                hi = 128.0L;
            }
            if (!(value > lo && value < hi))
            {
                tape_cc_bail(cc, "a floating constant out of an integer's range");
            }
            else
            {
                v->imm = tape_imm_normalize(to, to == TAPE_CLASS_U64 || to == TAPE_CLASS_PTR ? (int64_t)(uint64_t)value : (int64_t)value);
            }
        }
    }
    else if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
    {
        tape_cc_f80_push(cc, v, TAPE_CLASS_F80);
        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
        tape_x_rb(cc, to == TAPE_CLASS_F64 ? 0xddu : 0xd9u, 3, TAPE_RBP, slot);
        *v = (TapeValue){ .type = to_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    else if (to == TAPE_CLASS_BOOL)
    {
        if (v->kind == TAPE_VALUE_IMM)
        {
            tape_cc_f80_to_memory(cc, v);
        }
        tape_cc_f80_to_flags(cc, v, TAPE_CLASS_F80);
    }
    else
    {
        // To an integer: C truncates, so fistp runs under a control word that rounds toward zero (the caller's is put
        // back). 64 bits are stored, which hold every value of the narrower types; they are read at the type's width.
        // A narrow type stores through the next signed width instead (#4804, #4848): out of range (or NaN, Inf)
        // takes that width's indefinite value, where the 64-bit store's low bits would be read; a byte type at m16
        // and unsigned short at m32, as clang's code does.
        tape_cc_f80_push(cc, v, TAPE_CLASS_F80);
        const int32_t slot = tape_cc_temp_slot(cc, 16, 8);
        TapeValue result = { .type = to == TAPE_CLASS_U64 ? BUSTER_TAPE_T_ULONG : BUSTER_TAPE_T_LONG, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        tape_x_rb(cc, 0xd9, 7, TAPE_RBP, slot + 8);
        tape_x_rb(cc, 0xb7 | BUSTER_TAPE_X_0F, TAPE_R11, TAPE_RBP, slot + 8);
        tape_x_alu_ri(cc, TAPE_ALU_OR, TAPE_R11, 0x0c00, false);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_66, TAPE_R11, TAPE_RBP, slot + 10);
        tape_x_rb(cc, 0xd9, 5, TAPE_RBP, slot + 10);
        if (to == TAPE_CLASS_U64)
        {
            // From 2^63 on the value doesn't fit fistp's signed 64 bits: 2^63 is taken off before and its bit put
            // back after. (2^63 as a float, compared with the value under it on the stack.)
            const TapeValue two63 = { .type = BUSTER_TAPE_T_FLOAT, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot + 12 };
            tape_x_mov_mi(cc, &two63, 0x5f000000, 4);
            tape_x_rb(cc, 0xd9, 0, TAPE_RBP, slot + 12);
            tape_x_x87(cc, 0xdf, 0xe9);
            const uint32_t small = tape_cc_jump_if(cc, TAPE_CC_A, 0);
            tape_x_rb(cc, 0xd8, 4, TAPE_RBP, slot + 12);
            tape_x_rb(cc, 0xdf, 7, TAPE_RBP, slot);
            tape_x_rb(cc, 0xba | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, 7, TAPE_RBP, slot);
            tape_x_imm8(cc, 63);
            const uint32_t done = tape_cc_jump(cc, 0);
            tape_cc_patch_chain(cc, small, tape_cc_here(cc));
            tape_x_rb(cc, 0xdf, 7, TAPE_RBP, slot);
            tape_cc_patch_chain(cc, done, tape_cc_here(cc));
        }
        else if (to == TAPE_CLASS_I32 || to == TAPE_CLASS_U16)
        {
            // Through m32 (#4848): an unsigned short past int's range takes m32's indefinite value, low word 0.
            tape_x_rb(cc, 0xdb, 3, TAPE_RBP, slot);
        }
        else if (to == TAPE_CLASS_I16 || to == TAPE_CLASS_I8 || to == TAPE_CLASS_U8)
        {
            // Through m16 (#4848): an unsigned char past short's range takes m16's indefinite value, low byte 0.
            tape_x_rb(cc, 0xdf, 3, TAPE_RBP, slot);
        }
        else
        {
            tape_x_rb(cc, 0xdf, 7, TAPE_RBP, slot);
        }
        tape_x_rb(cc, 0xd9, 5, TAPE_RBP, slot + 8);
        *v = result;
        (void)tape_cc_convert_narrow(cc, v, to == TAPE_CLASS_U64 ? TAPE_CLASS_U64 : TAPE_CLASS_I64, to_type);
    }
    v->type = to_type;
}

// ---------------------------------------------------------------------------------------------------------------------
// Operators.

// a = a op b where one of the two is a long double; the other is of any arithmetic type. Both have decayed, and
// neither is a condition whose jumps wait.
static __attribute__((noinline)) void tape_cc_binary_f80(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb)
{
    const uint32_t operands = BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80);
    const bool compare = token >= TAPE_LT && token <= TAPE_NE;
    const bool arithmetic = token == TAPE_PLUS || token == TAPE_MINUS || token == TAPE_STAR || token == TAPE_SLASH;
    // A float or a double compared for equality with a long double constant it can't hold exactly: always false (always
    // true for !=), clang's -Wliteral-range, as tape_cc_binary_float's for a float and a double (#3820).
    const bool a_narrow = ca == TAPE_CLASS_F32 || ca == TAPE_CLASS_F64;
    const bool b_narrow = cb == TAPE_CLASS_F32 || cb == TAPE_CLASS_F64;
    if ((token == TAPE_EQ || token == TAPE_NE) && ((a_narrow && cb == TAPE_CLASS_F80 && b->kind == TAPE_VALUE_IMM) || (b_narrow && ca == TAPE_CLASS_F80 && a->kind == TAPE_VALUE_IMM)))
    {
        const long double constant = a_narrow ? tape_cc_imm_long_double(cc, b, cb) : tape_cc_imm_long_double(cc, a, ca);
        const uint32_t narrow = a_narrow ? ca : cb;
        if ((narrow == TAPE_CLASS_F32 ? (long double)(float)constant : (long double)(double)constant) != constant)
        {
            tape_cc_bail_warning(cc, "a float or a double compared with a long double constant it can't hold (-Wliteral-range)");
        }
    }
    if (!tape_class_in(ca, operands) || !tape_class_in(cb, operands))
    {
        tape_cc_bail(cc, "an operator on a long double and a value that isn't arithmetic");
    }
    else if (!compare && !arithmetic)
    {
        tape_cc_bail(cc, "an operator that floating operands don't have");
    }
    else if (__builtin_expect(cc->fp_query != 0, 0) && a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM)
    {
        // (__builtin_constant_p's argument in the program's environment, #4248: clang folds an exact result.)
        tape_cc_bail(cc, "a long double operation of constants in __builtin_constant_p's argument under FENV_ACCESS or strict exceptions");
    }
    else if (a->kind == TAPE_VALUE_IMM && b->kind == TAPE_VALUE_IMM && !tape_cc_fp_runtime(cc))
    {
        const long double x = tape_cc_imm_long_double(cc, a, ca);
        const long double y = tape_cc_imm_long_double(cc, b, cb);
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
            long double r = 0;
            switch (token)
            {
                case TAPE_PLUS: r = x + y; break;
                case TAPE_MINUS: r = x - y; break;
                case TAPE_STAR: r = x * y; break;
                default: r = x / y; break;
            }
            if (r != r && x == x && y == y)
            {
                // An invalid operation's NaN (0/0, inf - inf): the positive one, as clang folds it; the host's
                // instruction made the negative one.
                r = __builtin_nanl("");
            }
            a->type = BUSTER_TAPE_T_LDOUBLE;
            a->imm = tape_cc_f80_constant(cc, r);
        }
        a->flags = 0;
    }
    else if (compare)
    {
        // fucomip compares the stack's top with the value under it and sets the flags as an unsigned comparison
        // does, all of ZF, PF and CF where unordered: `a > b` and `a >= b` read them with a on top; `<` and `<=`
        // are those with the operands exchanged; == and != also test PF. An ordered comparison in the program's
        // environment (tape_cc_fp_runtime) is fcomip, which a quiet NaN makes raise invalid too.
        const bool exchanged = token == TAPE_LT || token == TAPE_LE;
        const bool signaling = token != TAPE_EQ && token != TAPE_NE && tape_cc_fp_runtime(cc);
        tape_cc_f80_push(cc, exchanged ? a : b, exchanged ? ca : cb);
        tape_cc_f80_push(cc, exchanged ? b : a, exchanged ? cb : ca);
        tape_x_x87(cc, 0xdf, signaling ? 0xf1u : 0xe9u);
        tape_x_x87(cc, 0xdd, 0xd8);
        a->kind = TAPE_VALUE_FLAGS;
        a->type = BUSTER_TAPE_T_INT;
        a->index = 0;
        a->flags = 0;
        a->true_list = 0;
        a->false_list = 0;
        if (token == TAPE_EQ)
        {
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
        // a under b on the stack: each of these is st1 = st1 op st0, popped.
        tape_cc_f80_push(cc, a, ca);
        tape_cc_f80_push(cc, b, cb);
        tape_x_x87(cc, 0xde, token == TAPE_PLUS ? 0xc1u : (token == TAPE_MINUS ? 0xe9u : (token == TAPE_STAR ? 0xc9u : 0xf9u)));
        tape_cc_f80_pop_temp(cc, a);
    }
    cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
}

// -x for a long double.
static void tape_cc_f80_negate(TapeCC* cc, TapeValue* v)
{
    if (v->kind == TAPE_VALUE_IMM)
    {
        v->imm = tape_cc_f80_constant(cc, -tape_cc_f80_value(cc, v));
    }
    else
    {
        tape_cc_f80_push(cc, v, TAPE_CLASS_F80);
        tape_x_x87(cc, 0xd9, 0xe0);
        tape_cc_f80_pop_temp(cc, v);
    }
}

// x++ or x-- of the long double object on top, whose value is used: a copy of the object is the result, and the
// object takes the copy with one added or taken off.
static void tape_cc_f80_postfix(TapeCC* cc, uint32_t token)
{
    TapeValue* const place = cc->vtop;
    TapeValue* const old = cc->vtop + 1;
    TapeValue* const sum = cc->vtop + 2;
    TapeValue* const one = cc->vtop + 3;
    tape_cc_ready(cc, place);
    tape_x_rm(cc, 0xdb, 5, place, 0);
    tape_cc_f80_pop_temp(cc, old);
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

#endif
