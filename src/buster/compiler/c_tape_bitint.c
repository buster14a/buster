// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// _BitInt(N) on the tape path (#4252: the compiler's own oracles in c_builtin_test.c, c_builtin_lower_test.c and
// c_check_builtin_bits_test.c; #4246's type). Included by c_tape_values.c after c_tape_complex.c.
//
// A _BitInt(N) of N to 128 bits has clang's x86-64 layout (tape_cc_bitint_type): 1, 2, 4 or 8 bytes aligned to their
// size to 64 bits, 16 bytes aligned to 8 past them. Its value is its low N bits; the bits past them in its bytes are
// unspecified to the psABI, so clang extends the value by its signedness where it stores one and makes it again from
// its low N bits where it reads one: so does the path. A value of N to 64 bits the path holds normalized in a 64-bit
// register (or as a constant), one past 64 bits as 16 normalized bytes of the frame. Its class, TAPE_CLASS_BITINT, is in
// no class set, so an operation that doesn't name it leaves the unit; this file has the ones that do: conversions to
// and from the other integer types and between widths (tape_cc_convert_bitint, behind tape_cc_convert_wide), stores
// (tape_cc_bitint_store); an overflow builtin's _BitInt result is c_tape_builtins.c's (tape_cc_overflow_bitint_store).

#ifndef BUSTER_C_TAPE_BITINT_C
#define BUSTER_C_TAPE_BITINT_C

#define BUSTER_TAPE_BITINT_NO_REGISTER 0xffu

static inline uint32_t tape_bitint_width(const TapeCC* cc, uint32_t type)
{
    return cc->types[tape_cc_unqualified(type) >> BUSTER_TAPE_TYPE_SHIFT].bit_width;
}

static inline bool tape_bitint_signed(const TapeCC* cc, uint32_t type)
{
    return (cc->types[tape_cc_unqualified(type) >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_SIGNED) != 0;
}

// A 64-bit register's low `width` bits extended by `is_signed` (width to 64).
static void tape_bitint_normalize(TapeCC* cc, uint32_t reg, uint32_t width, bool is_signed)
{
    if (width < 64u)
    {
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4u, reg);
        tape_x_imm8(cc, (int32_t)(64u - width));
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, is_signed ? 7u : 5u, reg);
        tape_x_imm8(cc, (int32_t)(64u - width));
    }
}

// A constant's low `width` bits extended by `is_signed`.
static inline int64_t tape_bitint_normalize_imm(int64_t value, uint32_t width, bool is_signed)
{
    const uint32_t shift = width < 64u ? 64u - width : 0u;
    return is_signed ? (int64_t)((uint64_t)value << shift) >> shift : (int64_t)(((uint64_t)value << shift) >> shift);
}

// A _BitInt value as its container's (tape_cc_convert_bitint's first step): of N to 64 bits a long's or an unsigned
// long's, normalized in a register (a constant as it is); past 64 bits 16 normalized bytes of the frame, an __int128's
// or an unsigned __int128's.
static void tape_bitint_out(TapeCC* cc, TapeValue* v)
{
    const uint32_t type = v->type;
    const uint32_t width = tape_bitint_width(cc, type);
    const bool is_signed = tape_bitint_signed(cc, type);
    const uint32_t size = tape_cc_size(cc, type);
    if (width <= 64u)
    {
        if (v->kind == TAPE_VALUE_IMM)
        {
            v->imm = tape_bitint_normalize_imm(v->imm, width, is_signed);
        }
        else if (v->kind != TAPE_VALUE_REG)
        {
            tape_cc_ready(cc, v);
            const uint32_t reg = tape_cc_gp_alloc(cc);
            const uint32_t load = size == 1u ? (0xb6u | BUSTER_TAPE_X_0F) : size == 2u ? (0xb7u | BUSTER_TAPE_X_0F) : size == 4u ? 0x8bu : (0x8bu | BUSTER_TAPE_X_W);
            tape_x_rm(cc, load, reg, v, 0);
            tape_cc_release(cc, v);
            tape_bitint_normalize(cc, reg, width, is_signed);
            *v = (TapeValue){ .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
        }
        v->type = is_signed ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG;
        v->flags = 0;
    }
    else
    {
        // (Its bytes' high half normalized into a copy of its own.)
        tape_cc_ready(cc, v);
        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
        const uint32_t reg = tape_cc_gp_alloc(cc);
        TapeValue high = *v;
        high.disp += 8;
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, reg, v, 0);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_RBP, slot);
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, reg, &high, 0);
        tape_cc_release(cc, v);
        tape_bitint_normalize(cc, reg, width - 64u, is_signed);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_RBP, slot + 8);
        cc->gp_free |= 1u << reg;
        *v = (TapeValue){ .type = is_signed ? BUSTER_TAPE_T_INT128 : BUSTER_TAPE_T_UINT128, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
}

// An integer value of class `from` (a general one, a 128-bit one) as _BitInt type `to_type`: its low bits normalized.
static void tape_bitint_in(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to_type)
{
    const uint32_t width = tape_bitint_width(cc, to_type);
    const bool is_signed = tape_bitint_signed(cc, to_type);
    const bool wide = tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128);
    if (!wide && !tape_class_in(from, BUSTER_TAPE_CLASSES_GP))
    {
        tape_cc_bail(cc, "a conversion to a _BitInt of a value that isn't an integer");
    }
    else if (v->kind == TAPE_VALUE_IMM && !wide && width <= 64u)
    {
        v->imm = tape_bitint_normalize_imm(tape_imm_normalize(from, v->imm), width, is_signed);
        v->type = to_type;
        v->flags = 0;
    }
    else
    {
        // The source's low 64 bits in a register, its high 64 in another (its extension's, a narrower one's).
        uint32_t low = 0;
        uint32_t high = BUSTER_TAPE_BITINT_NO_REGISTER;
        if (wide && v->kind == TAPE_VALUE_IMM)
        {
            uint64_t halves[2];
            tape_cc_wide_halves(cc, v, halves, halves + 1);
            low = tape_cc_gp_alloc(cc);
            tape_x_mov_ri(cc, low, (int64_t)halves[0], true);
            high = tape_cc_gp_alloc(cc);
            tape_x_mov_ri(cc, high, (int64_t)halves[1], true);
        }
        else if (wide && v->kind != TAPE_VALUE_REG)
        {
            tape_cc_ready(cc, v);
            TapeValue upper = *v;
            upper.disp += 8;
            low = tape_cc_gp_alloc(cc);
            tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, low, v, 0);
            high = tape_cc_gp_alloc(cc);
            tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, high, &upper, 0);
            tape_cc_release(cc, v);
        }
        else
        {
            // A 64-bit value: a general one extended by its signedness, or a 128-bit one's register (its 64 bits stand
            // for their extension, BUSTER_TAPE_VALUE_WIDE_SIGNED).
            const bool source_signed = wide ? (v->flags & BUSTER_TAPE_VALUE_WIDE_SIGNED) != 0 : tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED);
            if (!wide && (tape_class_sizes[from] < 8u || v->kind == TAPE_VALUE_FLAGS))
            {
                (void)tape_cc_convert_narrow(cc, v, from, source_signed ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG);
            }
            tape_cc_to_reg(cc, v, TAPE_CLASS_I64);
            low = v->reg;
            if (width > 64u)
            {
                high = tape_cc_gp_alloc(cc);
                tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, high, low);
                if (source_signed)
                {
                    tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 7u, high);
                    tape_x_imm8(cc, 63);
                }
                else
                {
                    tape_x_rr(cc, 0x31, high, high);
                }
            }
        }
        if (width <= 64u)
        {
            if (high != BUSTER_TAPE_BITINT_NO_REGISTER)
            {
                cc->gp_free |= 1u << high;
            }
            tape_bitint_normalize(cc, low, width, is_signed);
            *v = (TapeValue){ .type = to_type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)low };
        }
        else
        {
            tape_bitint_normalize(cc, high, width - 64u, is_signed);
            const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, low, TAPE_RBP, slot);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, high, TAPE_RBP, slot + 8);
            cc->gp_free |= (1u << low) | (1u << high);
            *v = (TapeValue){ .type = to_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        }
    }
}

// A conversion to or from a _BitInt (tape_cc_convert_wide's): from one, its value as its container's first
// (tape_bitint_out), then to a _BitInt its low bits (tape_bitint_in), to a general class or a 64-bit-or-narrower float
// tape_cc_convert_narrow's conversion of the container's value, to a 128-bit integer the container's (a 64-bit value
// standing for its extension). A long double, a __float128 and a _BitInt past 64 bits to a float leave.
static __attribute__((noinline, cold)) void tape_cc_convert_bitint(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    if (from == TAPE_CLASS_BITINT)
    {
        tape_bitint_out(cc, v);
        from = tape_cc_class(cc, v->type);
    }
    const bool from_wide = tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128);
    if (to == TAPE_CLASS_BITINT)
    {
        tape_bitint_in(cc, v, from, to_type);
    }
    else if (tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128))
    {
        if (from_wide)
        {
            v->type = to_type;
        }
        else if (v->kind == TAPE_VALUE_IMM)
        {
            v->flags = (uint8_t)(tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED) ? BUSTER_TAPE_VALUE_WIDE_SIGNED : 0);
            v->type = to_type;
        }
        else
        {
            tape_cc_to_reg(cc, v, TAPE_CLASS_I64);
            v->flags = (uint8_t)(tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED) ? BUSTER_TAPE_VALUE_WIDE_SIGNED : 0);
            v->type = to_type;
        }
    }
    else if (from_wide && tape_class_in(to, BUSTER_TAPE_CLASSES_GP) && to != TAPE_CLASS_BOOL)
    {
        // A wide _BitInt's low bytes (its copy in the frame), as the narrower type's.
        const uint32_t reg = tape_cc_gp_alloc(cc);
        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, reg, v, 0);
        *v = (TapeValue){ .type = BUSTER_TAPE_T_ULONG, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
        (void)tape_cc_convert_narrow(cc, v, TAPE_CLASS_U64, to_type);
    }
    else if (!from_wide && (tape_class_in(to, BUSTER_TAPE_CLASSES_GP) || tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT)))
    {
        (void)tape_cc_convert_narrow(cc, v, from, to_type);
    }
    else
    {
        tape_cc_bail(cc, "a _BitInt's conversion the path doesn't make (a long double's, a __float128's, a _Bool's of a wide one, or a wide one's to a float)");
    }
}

// A store to a _BitInt object (tape_cc_store_classes' rare branch): the value converted to the object's type, then its
// bytes: the container's low ones from a register or a constant, 16 bytes from a wide one's copy.
// A call's argument of or for a _BitInt (#4252: c_check_builtin_bits_test.c's rotations of each width): for a
// _BitInt's parameter (or a variadic one), the value converted to its type and passed as its container's value
// (tape_bitint_out: a long's or an unsigned long's register to 64 bits, an __int128's two registers past them, as
// clang passes it), whose type is the parameter's type returned; a _BitInt for another type's parameter converted to
// that type. Any other leaves at the argument's refusal. (The caller makes its classes again from the types: the
// call's loop keeps its own in registers, none of their addresses taken.)
static __attribute__((noinline, cold)) uint32_t tape_cc_bitint_argument(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    const uint32_t integers = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT);
    uint32_t type = to_type;
    if (to == TAPE_CLASS_BITINT && tape_class_in(from, integers))
    {
        if (BUSTER_TAPE_TYPES_DIFFER(v->type, to_type))
        {
            tape_cc_convert(cc, v, from, to_type);
        }
        tape_bitint_out(cc, v);
        type = v->type;
    }
    else if (to != TAPE_CLASS_BITINT && tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
    {
        tape_cc_convert(cc, v, from, to_type);
    }
    return type;
}

static void tape_cc_wide_result(TapeCC* cc, TapeValue* callee, uint32_t result_type);

// A call's _BitInt result (#4252): to 64 bits rax's low N bits made the value again (the psABI leaves the rest
// unspecified), past them rax and rdx to a temporary of the frame, which its reads make again.
static __attribute__((noinline, cold)) void tape_cc_bitint_result(TapeCC* cc, TapeValue* callee, uint32_t result_type)
{
    const uint32_t width = tape_bitint_width(cc, result_type);
    if (width <= 64u)
    {
        tape_bitint_normalize(cc, TAPE_RAX, width, tape_bitint_signed(cc, result_type));
        *callee = (TapeValue){ .type = result_type, .kind = TAPE_VALUE_REG, .reg = TAPE_RAX };
        cc->gp_free &= ~(1u << TAPE_RAX);
    }
    else
    {
        tape_cc_wide_result(cc, callee, result_type);
    }
}

// A return's value `v` (class `from`) as the function's _BitInt result (#4252): converted to it, then its container's
// value in rax, or in rax and rdx past 64 bits (the high half through r11 first, as tape_cc_wide_return's).
static __attribute__((noinline, cold)) void tape_cc_bitint_return(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t result_type)
{
    if (!tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT)))
    {
        tape_cc_bail(cc, "a return of a type the path doesn't return");
    }
    else
    {
        if (v->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, v);
        }
        if (BUSTER_TAPE_TYPES_DIFFER(v->type, result_type))
        {
            tape_cc_convert(cc, v, from, result_type);
        }
        tape_bitint_out(cc, v);
        const uint32_t container = tape_cc_class(cc, v->type);
        if (tape_class_in(container, BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_wide_to_memory(cc, v);
            tape_cc_ready(cc, v);
            tape_cc_wide_half_load(cc, TAPE_R11, v, true);
            tape_cc_wide_half_load(cc, TAPE_RAX, v, false);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_R11);
            tape_cc_release(cc, v);
        }
        else
        {
            tape_cc_load_into(cc, v, container, container, TAPE_RAX);
        }
        v->kind = TAPE_VALUE_VOID;
    }
}

// == and != with a _BitInt (#4252: c_check_builtin_bits_test.c's `x != 0` of its unsigned _BitInts): of two of one type,
// or of one and an integer constant its type holds exactly, whose comparison is of their values, so both are made
// 128-bit integers that hold every such value (an unsigned __int128 for an unsigned _BitInt(128), an __int128 for any
// other) and compared as those are. Another operator, a value of another type, and a constant the _BitInt's type
// doesn't hold (whose usual arithmetic conversions the path doesn't make) leave.
static __attribute__((noinline, cold)) void tape_cc_bitint_equality(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb)
{
    const TapeValue* const bitint = ca == TAPE_CLASS_BITINT ? a : b;
    const TapeValue* const other = ca == TAPE_CLASS_BITINT ? b : a;
    const uint32_t other_class = ca == TAPE_CLASS_BITINT ? cb : ca;
    const uint32_t width = tape_bitint_width(cc, bitint->type);
    const bool is_signed = tape_bitint_signed(cc, bitint->type);
    bool held = false;
    if (other_class == TAPE_CLASS_BITINT)
    {
        held = tape_cc_unqualified(other->type) == tape_cc_unqualified(bitint->type);
    }
    else if (other->kind == TAPE_VALUE_IMM && tape_class_in(other_class, BUSTER_TAPE_CLASSES_INTEGER))
    {
        const int64_t value = tape_imm_normalize(other_class, other->imm);
        const bool negative = tape_class_in(other_class, BUSTER_TAPE_CLASSES_SIGNED) && value < 0;
        const uint64_t magnitude = (uint64_t)value;
        const uint32_t bits = is_signed ? width - 1u : width;
        held = negative ? is_signed && (bits >= 64u || value >= -(int64_t)(UINT64_C(1) << bits)) : (bits >= 64u || magnitude < (UINT64_C(1) << bits));
    }
    if ((token != TAPE_EQ && token != TAPE_NE) || !held)
    {
        tape_cc_bail(cc, "an operation on a _BitInt the path doesn't make: one but == or != of one type or of a constant it holds");
    }
    else
    {
        const uint32_t container = width == 128u && !is_signed ? TAPE_CLASS_U128 : TAPE_CLASS_I128;
        const uint32_t type = container == TAPE_CLASS_U128 ? BUSTER_TAPE_T_UINT128 : BUSTER_TAPE_T_INT128;
        tape_cc_convert(cc, a, ca, type);
        tape_cc_convert(cc, b, cb, type);
        tape_cc_binary_wide(cc, token, a, b, container, container);
    }
}

static __attribute__((noinline, cold)) void tape_cc_bitint_store(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t from)
{
    const uint32_t type = target->type;
    const uint32_t size = tape_cc_size(cc, type);
    if (value->kind != TAPE_VALUE_IMM && from != TAPE_CLASS_BITINT && tape_bitint_width(cc, type) < 8u)
    {
        // A conditional's small constant arms carry no summary (BUSTER_TAPE_VALUE_ARMS: every other integer type holds
        // them), which a _BitInt of fewer than 8 bits may not: a value of another type stored to one leaves, but under
        // -w (a store is the one implicit conversion to a _BitInt the path makes).
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION, "a value of another type stored to a _BitInt of fewer than 8 bits, which a conditional's small arms may not fit (-Wconstant-conversion)");
    }
    if (from != TAPE_CLASS_BITINT || tape_cc_unqualified(value->type) != tape_cc_unqualified(type))
    {
        tape_cc_convert_bitint(cc, value, from, TAPE_CLASS_BITINT, tape_cc_unqualified(type));
    }
    if (cc->bail == NULL && size <= 8u)
    {
        tape_cc_ready(cc, target);
        if (value->kind == TAPE_VALUE_IMM)
        {
            const uint32_t reg = tape_cc_gp_alloc(cc);
            tape_x_mov_ri(cc, reg, value->imm, true);
            *value = (TapeValue){ .type = value->type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
        }
        else if (value->kind != TAPE_VALUE_REG)
        {
            // (A _BitInt object's own value, of the same type: its normalized bits.)
            tape_bitint_out(cc, value);
            tape_cc_to_reg(cc, value, TAPE_CLASS_I64);
        }
        const uint32_t store = tape_x_store_ops[size == 1u ? TAPE_CLASS_U8 : size == 2u ? TAPE_CLASS_U16 : size == 4u ? TAPE_CLASS_U32 : TAPE_CLASS_U64];
        tape_x_rm(cc, store, value->reg, target, 0);
        cc->gp_free |= 1u << value->reg;
    }
    else if (cc->bail == NULL)
    {
        if (value->kind != TAPE_VALUE_LOCAL || tape_cc_class(cc, value->type) != TAPE_CLASS_BITINT)
        {
            tape_bitint_out(cc, value);
        }
        tape_cc_copy_record(cc, target, value, 16);
    }
}

// The reason an implicit conversion to or from a _BitInt leaves the unit, or NULL (tape_cc_conversion_check's, #4252),
// with the reason's warning family (0: clang's error). A pointer's either way is -Wint-conversion's error; a const
// object's read and a conditional's constant arms, which clang may fold, leave as -Wconstant-conversion; a constant
// leaves where the target's width doesn't hold its value, as an integer's does but for a bit pattern's same width, and
// where a floating type, either way, is the other end (wider than clang).
// The width and the signedness of an integer type of class `cls` (a _BitInt's N, a _Bool's 1); false for another.
static bool tape_bitint_range(const TapeCC* cc, uint32_t type, uint32_t cls, uint32_t* width, bool* is_signed)
{
    bool integer = true;
    *width = 0;
    *is_signed = false;
    if (cls == TAPE_CLASS_BITINT)
    {
        *width = tape_bitint_width(cc, type);
        *is_signed = tape_bitint_signed(cc, type);
    }
    else if (cls == TAPE_CLASS_BOOL)
    {
        *width = 1;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
    {
        *width = tape_class_sizes[cls] * 8u;
        *is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128))
    {
        *width = 128;
        *is_signed = cls == TAPE_CLASS_I128;
    }
    else
    {
        integer = false;
    }
    return integer;
}

static __attribute__((noinline, cold)) const char* tape_cc_bitint_conversion_reason(const TapeCC* cc, const TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type, uint32_t* family, bool* same_width)
{
    // (A conversion whose target holds every value of its source, a const object's of one _BitInt type to the same
    // with another qualifier among them (#4252: c_check_builtin_bits_test.c's `const T x` passed as a T), changes no
    // value clang could fold: it is quiet.)
    uint32_t from_width = 0;
    uint32_t to_width = 0;
    bool from_signed = false;
    bool to_signed = false;
    const bool ranges = tape_bitint_range(cc, v->type, from, &from_width, &from_signed) && tape_bitint_range(cc, to_type, to, &to_width, &to_signed);
    const bool holds = ranges && ((from_signed == to_signed && to_width >= from_width) || (!from_signed && to_signed && to_width > from_width));
    const char* reason = NULL;
    *family = 0;
    if (to == TAPE_CLASS_PTR)
    {
        reason = "an integer made a pointer without a cast (-Wint-conversion)";
    }
    else if (from == TAPE_CLASS_PTR || from == TAPE_CLASS_ARRAY || from == TAPE_CLASS_FUNCTION)
    {
        reason = "a pointer made an integer without a cast (-Wint-conversion)";
    }
    else if (v->kind != TAPE_VALUE_IMM && holds)
    {
        reason = NULL;
    }
    else if (BUSTER_TAPE_CONST_READ(v) || (v->kind != TAPE_VALUE_IMM && (v->flags & BUSTER_TAPE_VALUE_ARMS) != 0))
    {
        reason = "a _BitInt's conversion of a const object's value or of a conditional's constant arms, which clang may fold (-Wconstant-conversion)";
        *family = BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION;
    }
    else if (v->kind == TAPE_VALUE_IMM && tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
    {
        reason = "a _BitInt's constant made a floating value (-Wimplicit-const-int-float-conversion)";
        *family = BUSTER_C_TAPE_QUIET_IMPLICIT_CONST_INT_FLOAT_CONVERSION;
    }
    else if (v->kind == TAPE_VALUE_IMM && !tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) && from != TAPE_CLASS_BITINT)
    {
        reason = "a floating constant made a _BitInt (-Wliteral-conversion)";
        *family = BUSTER_C_TAPE_QUIET_LITERAL_CONVERSION;
    }
    else if (v->kind == TAPE_VALUE_IMM && to != TAPE_CLASS_BOOL)
    {
        // The constant's bits by its own type (a _BitInt's normalized 64 bits as a long's or an unsigned long's: a wide
        // one isn't a constant), against the target's width and signedness.
        const uint32_t source = from == TAPE_CLASS_BITINT ? (tape_bitint_signed(cc, v->type) ? TAPE_CLASS_I64 : TAPE_CLASS_U64) : from;
        bool negative = false;
        const uint32_t bits = tape_imm_bits(cc, source, v, &negative);
        const bool to_wide = tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128);
        const uint32_t width = to == TAPE_CLASS_BITINT ? tape_bitint_width(cc, to_type) : to_wide ? 128u : tape_class_sizes[to] * 8u;
        const bool to_signed = to == TAPE_CLASS_BITINT ? tape_bitint_signed(cc, to_type) : (tape_class_in(to, BUSTER_TAPE_CLASSES_SIGNED) || to == TAPE_CLASS_I128);
        const bool quiet = negative ? bits <= width : (bits < width || (bits == width && !to_signed));
        reason = quiet ? NULL : "an integer constant an implicit conversion to or from a _BitInt changes (-Wconstant-conversion)";
        *family = BUSTER_C_TAPE_QUIET_CONSTANT_CONVERSION;
        *same_width = !negative && bits == width;
    }
    return reason;
}

#endif
