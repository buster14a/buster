// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The generic bit builtins on the tape path (#4252: c_check_builtin_bits_test.c's host oracle in
// main_unit_check_builtins.c, the bootstrap's last unit the path didn't write): popcountg, clzg, ctzg, bitreverseg,
// bswapg, clzs, ctzs and C23's __builtin_stdc_ ones, as clang 23 checks and computes them (c_check_builtin_bits.c has
// the full pipeline's). Included by c_tape_expr.c after c_tape_atomic.c.
//
// An operand of N bits, 1 to 128 (a _Bool's 1, an integer type's, an __int128's or a _BitInt's), is held as its N
// bits zero-extended in a register, past 64 bits in two (TapeBits), and each builtin is a few instructions over three
// counts of it: the index of its highest bit set (bsr, -1 for zero), of its lowest (bsf, a value given for zero) and
// its population (popcnt, or the path's count where the function's target hasn't it). bit_floor and bit_ceil set one
// bit (bts) where the index says; bitreverseg and bswapg reverse 64 or 128 bits and shift the rest out. A rotation's
// count, of any integer type, is its mathematical remainder modulo N (clang's NormalizeRotateAmount: a negative one
// rotates the other way), a mask's where N is a power of two and div's otherwise, and the rotation is
// (x << m) | (x >> (N - m)) in N bits, whose shifts give x for an m of 0 at every N to 128.
//
// A call of constants of 64 bits or fewer folds as clang's evaluator folds it (a constant expression's too); a wider
// constant, a value in a constant expression, clzg's and ctzg's zero without their second argument, clzs's and ctzs's,
// an enumeration and every type clang refuses leave. A runtime call evaluates its arguments once, as the full
// pipeline's does (clang's code evaluates bitreverseg's and bswapg's twice).

#ifndef BUSTER_C_TAPE_STDBIT_C
#define BUSTER_C_TAPE_STDBIT_C

// An operand's N bits in registers: `lo` its low 64 (all of them to 64 bits), `hi` the rest past 64 bits.
typedef struct TapeBits TapeBits;
struct TapeBits
{
    uint32_t width;
    uint32_t lo;
    uint32_t hi;
    bool wide;
};

// The width of an integer of type `type` and class `cls` (a _Bool's 1, a _BitInt's N) and its signedness, or 0 for a
// type the builtins don't take: a pointer, a floating type, and an enumeration, which the stdc ones refuse and the path
// leaves for all.
static uint32_t tape_bits_width(const TapeCC* cc, uint32_t type, uint32_t cls, bool* is_signed)
{
    const bool enumeration = tape_cc_unqualified(type) >= BUSTER_TAPE_ENUM_HANDLE;
    uint32_t width = 0;
    *is_signed = false;
    if (cls == TAPE_CLASS_BITINT)
    {
        width = tape_bitint_width(cc, type);
        *is_signed = tape_bitint_signed(cc, type);
    }
    else if (cls == TAPE_CLASS_BOOL)
    {
        width = 1;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
    {
        width = tape_class_sizes[cls] * 8u;
        *is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
    }
    else if (cls == TAPE_CLASS_I128 || cls == TAPE_CLASS_U128)
    {
        width = 128;
        *is_signed = cls == TAPE_CLASS_I128;
    }
    return enumeration ? 0u : width;
}

// ---------------------------------------------------------------------------------------------------------------------
// Folds: the operand's bits as an unsigned __int128.

static unsigned __int128 tape_bits_mask_of(uint32_t width)
{
    return width >= 128u ? ~(unsigned __int128)0 : (((unsigned __int128)1 << width) - 1u);
}

static int32_t tape_bits_highest_of(unsigned __int128 x)
{
    const uint64_t high = (uint64_t)(x >> 64);
    const uint64_t low = (uint64_t)x;
    return high != 0 ? 127 - __builtin_clzll(high) : (low != 0 ? 63 - __builtin_clzll(low) : -1);
}

static int32_t tape_bits_lowest_of(unsigned __int128 x, int32_t zero)
{
    const uint64_t high = (uint64_t)(x >> 64);
    const uint64_t low = (uint64_t)x;
    return low != 0 ? __builtin_ctzll(low) : (high != 0 ? 64 + __builtin_ctzll(high) : zero);
}

static int32_t tape_bits_population_of(unsigned __int128 x)
{
    return __builtin_popcountll((uint64_t)x) + __builtin_popcountll((uint64_t)(x >> 64));
}

// Builtin `id` of `x`'s `width` bits and its second argument (clzg's and ctzg's result for zero, a rotation's count),
// into `*out` (a result of the operand's type within its width); false where clang leaves it undefined.
static bool tape_bits_fold(uint32_t id, uint32_t width, unsigned __int128 x, __int128 second, bool has_second, unsigned __int128* out)
{
    const unsigned __int128 mask = tape_bits_mask_of(width);
    const unsigned __int128 flipped = ~x & mask;
    const int32_t n = (int32_t)width;
    const int32_t high = tape_bits_highest_of(x);
    bool defined = true;
    __int128 r = 0;
    switch (id)
    {
        case CBUILTIN_POPCOUNTG:
        case CBUILTIN_STDC_COUNT_ONES: r = tape_bits_population_of(x); break;
        case CBUILTIN_STDC_COUNT_ZEROS: r = n - tape_bits_population_of(x); break;
        case CBUILTIN_STDC_HAS_SINGLE_BIT: r = tape_bits_population_of(x) == 1; break;
        case CBUILTIN_CLZG:
        case CBUILTIN_CLZS:
        case CBUILTIN_STDC_LEADING_ZEROS:
            defined = x != 0 || has_second || id == CBUILTIN_STDC_LEADING_ZEROS;
            r = x == 0 && has_second ? second : (__int128)(n - 1 - high);
            break;
        case CBUILTIN_CTZG:
        case CBUILTIN_CTZS:
        case CBUILTIN_STDC_TRAILING_ZEROS:
            defined = x != 0 || has_second || id == CBUILTIN_STDC_TRAILING_ZEROS;
            r = x == 0 && has_second ? second : (__int128)tape_bits_lowest_of(x, n);
            break;
        case CBUILTIN_STDC_LEADING_ONES: r = n - 1 - tape_bits_highest_of(flipped); break;
        case CBUILTIN_STDC_TRAILING_ONES: r = tape_bits_lowest_of(flipped, n); break;
        case CBUILTIN_STDC_FIRST_LEADING_ONE: r = high < 0 ? 0 : n - high; break;
        case CBUILTIN_STDC_FIRST_LEADING_ZERO: r = tape_bits_highest_of(flipped) < 0 ? 0 : n - tape_bits_highest_of(flipped); break;
        case CBUILTIN_STDC_FIRST_TRAILING_ONE: r = tape_bits_lowest_of(x, -1) + 1; break;
        case CBUILTIN_STDC_FIRST_TRAILING_ZERO: r = tape_bits_lowest_of(flipped, -1) + 1; break;
        case CBUILTIN_STDC_BIT_WIDTH: r = high + 1; break;
        case CBUILTIN_STDC_BIT_FLOOR: r = high < 0 ? 0 : (__int128)((unsigned __int128)1 << high); break;
        case CBUILTIN_STDC_BIT_CEIL:
        {
            const int32_t bits = x <= 1u ? 0 : tape_bits_highest_of(x - 1u) + 1;
            r = bits >= n ? 0 : (__int128)((unsigned __int128)1 << bits);
            break;
        }
        case CBUILTIN_BITREVERSEG:
        {
            unsigned __int128 reversed = 0;
            for (uint32_t i = 0; i < width; i += 1)
            {
                reversed |= ((x >> i) & 1u) << (width - 1u - i);
            }
            r = (__int128)reversed;
            break;
        }
        case CBUILTIN_BSWAPG:
        {
            unsigned __int128 swapped = x;
            if (width >= 16u)
            {
                swapped = 0;
                for (uint32_t i = 0; i < width / 8u; i += 1)
                {
                    swapped |= ((x >> (8u * i)) & 0xffu) << (width - 8u - 8u * i);
                }
            }
            r = (__int128)swapped;
            break;
        }
        case CBUILTIN_STDC_ROTATE_LEFT:
        case CBUILTIN_STDC_ROTATE_RIGHT:
        {
            __int128 m = second % n;
            m += m < 0 ? n : 0;
            m = id == CBUILTIN_STDC_ROTATE_RIGHT ? (n - m) % n : m;
            r = m == 0 ? (__int128)x : (__int128)(((x << m) | (x >> (n - m))) & mask);
            break;
        }
        default:
            defined = false;
            break;
    }
    *out = (unsigned __int128)r;
    return defined;
}

// ---------------------------------------------------------------------------------------------------------------------
// Runtime code: the operand in registers, r11 the scratch register throughout.

// A register's bits past `width` cleared (width under 64).
static void tape_bits_clear_above(TapeCC* cc, uint32_t reg, uint32_t width)
{
    if (width < 64u)
    {
        tape_x_mov_ri(cc, TAPE_R11, (int64_t)((UINT64_C(1) << width) - 1u), false);
        tape_x_rr(cc, 0x23 | BUSTER_TAPE_X_W, reg, TAPE_R11);
    }
}

// The operand `v`, of class `cls`, `width` bits, into registers.
static void tape_bits_load(TapeCC* cc, TapeValue* v, uint32_t cls, uint32_t width, bool is_signed, TapeBits* bits)
{
    uint32_t from = cls;
    if (v->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, v);
    }
    if (cls == TAPE_CLASS_BITINT)
    {
        // (Its container's value: a long's or an unsigned long's to 64 bits, 16 bytes of the frame past them.)
        tape_bitint_out(cc, v);
        from = tape_cc_class(cc, v->type);
    }
    bits->width = width;
    bits->wide = width > 64u;
    bits->hi = BUSTER_TAPE_BITINT_NO_REGISTER;
    if (bits->wide)
    {
        tape_cc_wide_to_memory(cc, v);
        bits->lo = tape_cc_gp_alloc(cc);
        bits->hi = tape_cc_gp_alloc(cc);
        tape_cc_ready(cc, v);
        tape_cc_wide_half_load(cc, bits->lo, v, false);
        tape_cc_wide_half_load(cc, bits->hi, v, true);
        tape_cc_release(cc, v);
        tape_bits_clear_above(cc, bits->hi, width - 64u);
    }
    else
    {
        bits->lo = tape_cc_gp_alloc(cc);
        tape_cc_load_into(cc, v, from, is_signed ? TAPE_CLASS_I64 : TAPE_CLASS_U64, bits->lo);
        tape_bits_clear_above(cc, bits->lo, width);
    }
    v->kind = TAPE_VALUE_VOID;
}

// `dst` = the index of the operand's highest bit set, -1 where it is zero.
static void tape_bits_highest(TapeCC* cc, uint32_t dst, const TapeBits* bits)
{
    tape_x_mov_ri(cc, dst, -1, true);
    tape_x_rr(cc, 0xbd | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, bits->lo);
    tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, dst, TAPE_R11);
    if (bits->wide)
    {
        tape_x_rr(cc, 0xbd | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, bits->hi);
        tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, TAPE_R11, 64);
        tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, dst, TAPE_R11);
    }
}

// `dst` = the index of the operand's lowest bit set, `zero` where it is zero.
static void tape_bits_lowest(TapeCC* cc, uint32_t dst, const TapeBits* bits, int32_t zero)
{
    tape_x_mov_ri(cc, dst, zero, true);
    if (bits->wide)
    {
        tape_x_rr(cc, 0xbc | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, bits->hi);
        tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, TAPE_R11, 64);
        tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, dst, TAPE_R11);
    }
    tape_x_rr(cc, 0xbc | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, bits->lo);
    tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, dst, TAPE_R11);
}

// `dst` = the operand's population.
static void tape_bits_population(TapeCC* cc, uint32_t dst, const TapeBits* bits)
{
    if (cc->function_popcnt)
    {
        tape_x_rr(cc, 0xb8 | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, dst, bits->lo);
        if (bits->wide)
        {
            tape_x_rr(cc, 0xb8 | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, bits->hi);
            tape_x_rr(cc, 0x03 | BUSTER_TAPE_X_W, dst, TAPE_R11);
        }
    }
    else
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, dst, bits->lo);
        tape_cc_popcount(cc, dst, true);
        if (bits->wide)
        {
            const uint32_t t = tape_cc_gp_alloc(cc);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, t, bits->hi);
            tape_cc_popcount(cc, t, true);
            tape_x_rr(cc, 0x03 | BUSTER_TAPE_X_W, dst, t);
            cc->gp_free |= (1u << t) & BUSTER_TAPE_GP_TEMPS;
        }
    }
}

// The operand's bits flipped within its width.
static void tape_bits_flip(TapeCC* cc, const TapeBits* bits)
{
    tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 2, bits->lo);
    if (bits->wide)
    {
        tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 2, bits->hi);
        tape_bits_clear_above(cc, bits->hi, bits->width - 64u);
    }
    else
    {
        tape_bits_clear_above(cc, bits->lo, bits->width);
    }
}

// ZF set where the operand is zero.
static void tape_bits_zero_test(TapeCC* cc, const TapeBits* bits)
{
    if (bits->wide)
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, bits->lo);
        tape_x_rr(cc, 0x0b | BUSTER_TAPE_X_W, TAPE_R11, bits->hi);
    }
    else
    {
        tape_x_rr(cc, 0x85 | BUSTER_TAPE_X_W, bits->lo, bits->lo);
    }
}

// The operand's registers the one bit at index `index` (a register, -1 to 128) where it is in [0, `below`), else zero:
// bit_floor's and bit_ceil's power of two.
static void tape_bits_power(TapeCC* cc, TapeBits* bits, uint32_t index, uint32_t below)
{
    tape_x_rr(cc, 0x31, bits->lo, bits->lo);
    tape_x_rr(cc, 0xab | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, index, bits->lo);
    if (bits->wide)
    {
        tape_x_rr(cc, 0x31, bits->hi, bits->hi);
        tape_x_rr(cc, 0xab | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, index, bits->hi);
        tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
        tape_x_alu_ri(cc, TAPE_ALU_CMP, index, 64, true);
        tape_x_rr(cc, 0x4d | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, bits->lo, TAPE_R11);
        tape_x_rr(cc, 0x4c | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, bits->hi, TAPE_R11);
        tape_x_alu_ri(cc, TAPE_ALU_CMP, index, (int32_t)below, true);
        tape_x_rr(cc, 0x4d | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, bits->hi, TAPE_R11);
    }
    else
    {
        tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
        tape_x_alu_ri(cc, TAPE_ALU_CMP, index, (int32_t)below, true);
        tape_x_rr(cc, 0x4d | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, bits->lo, TAPE_R11);
    }
    tape_x_alu_ri(cc, TAPE_ALU_CMP, index, -1, true);
    tape_x_rr(cc, 0x44 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, bits->lo, TAPE_R11);
}

// bswap of a 64-bit register.
static void tape_x_bswap64(TapeCC* cc, uint32_t reg)
{
    uint8_t* const p = cc->cp;
    p[0] = (uint8_t)(0x48u | (reg >> 3));
    p[1] = 0x0f;
    p[2] = (uint8_t)(0xc8u | (reg & 7u));
    cc->cp = p + 3;
}

// A 64-bit register's bits reversed: its bytes' order (bswap), then each byte's (tape_cc_bits_in_bytes_reversed).
static void tape_bits_reverse64(TapeCC* cc, uint32_t reg)
{
    tape_x_bswap64(cc, reg);
    tape_cc_bits_in_bytes_reversed(cc, reg, true);
}

// The operand's registers shifted right by the constant `k`, below its 128 (past 64 bits) or 64.
static void tape_bits_shift_right(TapeCC* cc, TapeBits* bits, uint32_t k)
{
    if (!bits->wide && k != 0)
    {
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, bits->lo);
        tape_x_imm8(cc, (int32_t)k);
    }
    else if (bits->wide && k >= 64u)
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, bits->lo, bits->hi);
        tape_x_rr(cc, 0x31, bits->hi, bits->hi);
        if (k != 64u)
        {
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, bits->lo);
            tape_x_imm8(cc, (int32_t)(k - 64u));
        }
    }
    else if (bits->wide && k != 0)
    {
        // shrd lo, hi, k; shr hi, k.
        tape_x_rr(cc, 0xac | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, bits->hi, bits->lo);
        tape_x_imm8(cc, (int32_t)k);
        tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 5, bits->hi);
        tape_x_imm8(cc, (int32_t)k);
    }
}

// A pair (lo, hi) shifted left or right by cl, 0 to 128 (128's is 0's: the rotation's x | x).
static void tape_bits_shift_pair(TapeCC* cc, uint32_t lo, uint32_t hi, bool right)
{
    if (right)
    {
        tape_x_rr(cc, 0xad | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, hi, lo);
        tape_x_rr(cc, 0xd3 | BUSTER_TAPE_X_W, 5, hi);
    }
    else
    {
        tape_x_rr(cc, 0xa5 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, lo, hi);
        tape_x_rr(cc, 0xd3 | BUSTER_TAPE_X_W, 4, lo);
    }
    tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
    tape_x_rr(cc, 0xf6, 0, TAPE_RCX);
    tape_x_imm8(cc, 64);
    tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, right ? lo : hi, right ? hi : lo);
    tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, right ? hi : lo, TAPE_R11);
}

// A rotation's count `count` (class `cls`) as its remainder modulo `width`, 0 to width - 1, in rcx (taken).
static void tape_bits_rotation_count(TapeCC* cc, TapeValue* count, uint32_t cls, uint32_t width)
{
    if (count->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, count);
    }
    const bool is_signed = cls == TAPE_CLASS_BITINT ? tape_bitint_signed(cc, count->type) : tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || cls == TAPE_CLASS_I128;
    uint32_t from = cls;
    if (cls == TAPE_CLASS_BITINT)
    {
        tape_bitint_out(cc, count);
        from = tape_cc_class(cc, count->type);
    }
    const bool wide = tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128);
    tape_cc_gp_evict(cc, TAPE_RCX);
    tape_cc_gp_take(cc, TAPE_RCX);
    if ((width & (width - 1u)) == 0)
    {
        // A power of two's: the low bits, a negative count's two's complement among them.
        if (wide)
        {
            tape_cc_wide_to_memory(cc, count);
            tape_cc_ready(cc, count);
            tape_cc_wide_half_load(cc, TAPE_RCX, count, false);
            tape_cc_release(cc, count);
        }
        else
        {
            tape_cc_load_into(cc, count, from, TAPE_CLASS_I64, TAPE_RCX);
        }
        tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_RCX, (int32_t)(width - 1u), true);
    }
    else
    {
        // div (idiv where the count is signed) by `width` in r11: a 128-bit count's high half's remainder made
        // nonnegative, times 2^64's remainder, and its low half's (unsigned), whose sum's remainder is the count's.
        tape_cc_gp_evict(cc, TAPE_RAX);
        tape_cc_gp_take(cc, TAPE_RAX);
        tape_cc_gp_evict(cc, TAPE_RDX);
        tape_cc_gp_take(cc, TAPE_RDX);
        if (wide)
        {
            tape_cc_wide_to_memory(cc, count);
            tape_cc_ready(cc, count);
            tape_cc_wide_half_load(cc, TAPE_RAX, count, true);
            tape_cc_wide_half_load(cc, TAPE_RCX, count, false);
            tape_cc_release(cc, count);
        }
        else
        {
            tape_cc_load_into(cc, count, from, is_signed ? TAPE_CLASS_I64 : TAPE_CLASS_U64, TAPE_RAX);
        }
        tape_x_mov_ri(cc, TAPE_R11, (int64_t)width, false);
        if (is_signed)
        {
            // cqo; idiv r11; a negative remainder plus the width.
            uint8_t* const p = cc->cp;
            p[0] = 0x48;
            p[1] = 0x99;
            cc->cp = p + 2;
            tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 7, TAPE_R11);
            tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RDX, (int32_t)width);
            tape_x_rr(cc, 0x85 | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_RDX);
            tape_x_rr(cc, 0x48 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_RAX);
        }
        else
        {
            tape_x_rr(cc, 0x31, TAPE_RDX, TAPE_RDX);
            tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 6, TAPE_R11);
        }
        if (wide)
        {
            // rdx = high's remainder times 2^64 mod width; then the low half's remainder added, and the sum's taken.
            const uint64_t power = (uint64_t)((((unsigned __int128)1) << 64) % width);
            tape_x_rr(cc, 0x69 | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_RDX);
            tape_x_imm32(cc, (int32_t)power);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RCX);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RCX, TAPE_RDX);
            tape_x_rr(cc, 0x31, TAPE_RDX, TAPE_RDX);
            tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 6, TAPE_R11);
            tape_x_rr(cc, 0x03 | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_RCX);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RDX);
            tape_x_rr(cc, 0x31, TAPE_RDX, TAPE_RDX);
            tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 6, TAPE_R11);
        }
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RCX, TAPE_RDX);
        cc->gp_free |= (1u << TAPE_RAX) | (1u << TAPE_RDX);
    }
    count->kind = TAPE_VALUE_VOID;
}

// The operand rotated by rcx's count (0 to width - 1): (x << m) | (x >> (width - m)) within its width, rcx's count
// made width - m between the two shifts.
static void tape_bits_rotate(TapeCC* cc, TapeBits* bits, bool right)
{
    const uint32_t width = bits->width;
    if (!bits->wide)
    {
        const uint32_t a = tape_cc_gp_alloc(cc);
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, a, bits->lo);
        tape_x_rr(cc, 0xd3 | BUSTER_TAPE_X_W, right ? 5u : 4u, a);
        tape_x_mov_ri(cc, TAPE_R11, (int64_t)width, false);
        tape_x_rr(cc, 0x2b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RCX);
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RCX, TAPE_R11);
        tape_x_rr(cc, 0xd3 | BUSTER_TAPE_X_W, right ? 4u : 5u, bits->lo);
        tape_x_rr(cc, 0x0b | BUSTER_TAPE_X_W, bits->lo, a);
        tape_bits_clear_above(cc, bits->lo, width);
        cc->gp_free |= (1u << a) & BUSTER_TAPE_GP_TEMPS;
    }
    else
    {
        const uint32_t a_lo = tape_cc_gp_alloc(cc);
        const uint32_t a_hi = tape_cc_gp_alloc(cc);
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, a_lo, bits->lo);
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, a_hi, bits->hi);
        tape_bits_shift_pair(cc, a_lo, a_hi, right);
        tape_x_mov_ri(cc, TAPE_R11, (int64_t)width, false);
        tape_x_rr(cc, 0x2b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RCX);
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RCX, TAPE_R11);
        tape_bits_shift_pair(cc, bits->lo, bits->hi, !right);
        tape_x_rr(cc, 0x0b | BUSTER_TAPE_X_W, bits->lo, a_lo);
        tape_x_rr(cc, 0x0b | BUSTER_TAPE_X_W, bits->hi, a_hi);
        tape_bits_clear_above(cc, bits->hi, width - 64u);
        cc->gp_free |= ((1u << a_lo) | (1u << a_hi)) & BUSTER_TAPE_GP_TEMPS;
    }
    cc->gp_free |= 1u << TAPE_RCX;
}

// The builtin's count of the operand into `dst` (an int's or an unsigned int's), with the fallback for zero in
// `fallback` where clzg or ctzg has one (else BUSTER_TAPE_BITINT_NO_REGISTER).
static void tape_bits_count(TapeCC* cc, uint32_t id, TapeBits* bits, uint32_t dst, uint32_t fallback)
{
    const int32_t n = (int32_t)bits->width;
    const bool ones = id == CBUILTIN_STDC_LEADING_ONES || id == CBUILTIN_STDC_TRAILING_ONES || id == CBUILTIN_STDC_FIRST_LEADING_ZERO ||
                      id == CBUILTIN_STDC_FIRST_TRAILING_ZERO;
    if (ones)
    {
        tape_bits_flip(cc, bits);
    }
    switch (id)
    {
        case CBUILTIN_POPCOUNTG:
        case CBUILTIN_STDC_COUNT_ONES:
            tape_bits_population(cc, dst, bits);
            break;
        case CBUILTIN_STDC_COUNT_ZEROS:
            tape_bits_population(cc, dst, bits);
            tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 3, dst);
            tape_x_alu_ri(cc, TAPE_ALU_ADD, dst, n, true);
            break;
        case CBUILTIN_STDC_HAS_SINGLE_BIT:
            // 1 where the population is 1: cmp, then cmove of a 1 over a 0, moves that keep the flags.
            tape_bits_population(cc, dst, bits);
            tape_x_alu_ri(cc, TAPE_ALU_CMP, dst, 1, true);
            tape_x_mov_ri(cc, dst, 0, true);
            tape_x_mov_ri(cc, TAPE_R11, 1, true);
            tape_x_rr(cc, 0x44 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, dst, TAPE_R11);
            break;
        case CBUILTIN_CLZG:
        case CBUILTIN_CLZS:
        case CBUILTIN_STDC_LEADING_ZEROS:
        case CBUILTIN_STDC_LEADING_ONES:
            // width - 1 - the highest index (width for zero).
            tape_bits_highest(cc, dst, bits);
            tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 3, dst);
            tape_x_alu_ri(cc, TAPE_ALU_ADD, dst, n - 1, true);
            break;
        case CBUILTIN_CTZG:
        case CBUILTIN_CTZS:
        case CBUILTIN_STDC_TRAILING_ZEROS:
        case CBUILTIN_STDC_TRAILING_ONES:
            tape_bits_lowest(cc, dst, bits, n);
            break;
        case CBUILTIN_STDC_FIRST_LEADING_ONE:
        case CBUILTIN_STDC_FIRST_LEADING_ZERO:
            // The bit width b (0 for zero), then width + 1 - b where it isn't 0.
            tape_bits_highest(cc, dst, bits);
            tape_x_alu_ri(cc, TAPE_ALU_ADD, dst, 1, true);
            tape_x_mov_ri(cc, TAPE_R11, (int64_t)(n + 1), false);
            tape_x_rr(cc, 0x2b | BUSTER_TAPE_X_W, TAPE_R11, dst);
            tape_x_rr(cc, 0x85 | BUSTER_TAPE_X_W, dst, dst);
            tape_x_rr(cc, 0x45 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, dst, TAPE_R11);
            break;
        case CBUILTIN_STDC_FIRST_TRAILING_ONE:
        case CBUILTIN_STDC_FIRST_TRAILING_ZERO:
            tape_bits_lowest(cc, dst, bits, -1);
            tape_x_alu_ri(cc, TAPE_ALU_ADD, dst, 1, true);
            break;
        case CBUILTIN_STDC_BIT_WIDTH:
            tape_bits_highest(cc, dst, bits);
            tape_x_alu_ri(cc, TAPE_ALU_ADD, dst, 1, true);
            break;
        default:
            break;
    }
    if (fallback != BUSTER_TAPE_BITINT_NO_REGISTER)
    {
        tape_bits_zero_test(cc, bits);
        tape_x_rr(cc, 0x44 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, dst, fallback);
    }
}

// The builtin's result of the operand's own type, in its registers: bit_floor's, bit_ceil's, a rotation's,
// bitreverseg's and bswapg's. A rotation's count is in rcx.
static void tape_bits_same_type(TapeCC* cc, uint32_t id, TapeBits* bits)
{
    const uint32_t width = bits->width;
    switch (id)
    {
        case CBUILTIN_STDC_BIT_FLOOR:
        case CBUILTIN_STDC_BIT_CEIL:
        {
            const uint32_t index = tape_cc_gp_alloc(cc);
            if (id == CBUILTIN_STDC_BIT_CEIL)
            {
                // The bit width of x - 1, x made 1 where it is 0 (bit_ceil's 1 for 0 and 1).
                tape_bits_zero_test(cc, bits);
                tape_x_mov_ri(cc, index, 1, true);
                tape_x_rr(cc, 0x44 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, bits->lo, index);
                tape_x_alu_ri(cc, TAPE_ALU_SUB, bits->lo, 1, true);
                if (bits->wide)
                {
                    tape_x_alu_ri(cc, 3, bits->hi, 0, true);
                }
            }
            tape_bits_highest(cc, index, bits);
            if (id == CBUILTIN_STDC_BIT_CEIL)
            {
                tape_x_alu_ri(cc, TAPE_ALU_ADD, index, 1, true);
            }
            tape_bits_power(cc, bits, index, width);
            cc->gp_free |= (1u << index) & BUSTER_TAPE_GP_TEMPS;
            break;
        }
        case CBUILTIN_STDC_ROTATE_LEFT:
        case CBUILTIN_STDC_ROTATE_RIGHT:
            tape_bits_rotate(cc, bits, id == CBUILTIN_STDC_ROTATE_RIGHT);
            break;
        case CBUILTIN_BITREVERSEG:
        case CBUILTIN_BSWAPG:
            if (id == CBUILTIN_BITREVERSEG || width >= 16u)
            {
                // Its 64 or 128 bits reversed (their bytes for bswapg), the halves' roles swapped, and the bits past
                // the width shifted out.
                if (id == CBUILTIN_BITREVERSEG)
                {
                    tape_bits_reverse64(cc, bits->lo);
                }
                else
                {
                    tape_x_bswap64(cc, bits->lo);
                }
                if (bits->wide)
                {
                    if (id == CBUILTIN_BITREVERSEG)
                    {
                        tape_bits_reverse64(cc, bits->hi);
                    }
                    else
                    {
                        tape_x_bswap64(cc, bits->hi);
                    }
                    const uint32_t lo = bits->lo;
                    bits->lo = bits->hi;
                    bits->hi = lo;
                }
                tape_bits_shift_right(cc, bits, (bits->wide ? 128u : 64u) - width);
            }
            break;
        default:
            break;
    }
}

// A generic bit builtin's call (#4252), c_tape_builtins.c's for the catalog's identities from bitreverseg to
// stdc_rotate_right but the clrsbs.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_stdbit(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    BUSTER_TAPE_STREAM_REFUSE(cc, "a generic bit builtin (c_tape_stdbit.c)");
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const bool fallback = id == CBUILTIN_CLZG || id == CBUILTIN_CTZG;
    const bool rotate = id == CBUILTIN_STDC_ROTATE_LEFT || id == CBUILTIN_STDC_ROTATE_RIGHT;
    const bool any_sign = id == CBUILTIN_BITREVERSEG || id == CBUILTIN_BSWAPG;
    const bool fixed = id == CBUILTIN_CLZS || id == CBUILTIN_CTZS;
    const bool stdc = id >= CBUILTIN_STDC_LEADING_ZEROS && id <= CBUILTIN_STDC_BIT_CEIL;
    const bool same_type = any_sign || rotate || id == CBUILTIN_STDC_BIT_FLOOR || id == CBUILTIN_STDC_BIT_CEIL;
    const uint32_t least = rotate ? 2u : 1u;
    const uint32_t most = rotate || fallback ? 2u : 1u;
    uint32_t cls = argc >= 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    if (fixed && argc == 1u && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT)))
    {
        // clzs's and ctzs's unsigned short parameter: the argument converted as a prototyped call's.
        const uint32_t param = BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT);
        if (BUSTER_TAPE_TYPES_DIFFER(args->type, param))
        {
            if (BUSTER_TAPE_CONVERSION_TARGET(cls, TAPE_CLASS_U16) && BUSTER_TAPE_CONVERSION_SUSPECT(args, cls, TAPE_CLASS_U16, 0u))
            {
                tape_cc_conversion_check(cc, args, param, 0u, BUSTER_TAPE_GATE_EVALUATED);
            }
            if (args->kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, args);
            }
            tape_cc_convert(cc, args, cls, param);
        }
        cls = TAPE_CLASS_U16;
    }
    bool is_signed = false;
    const uint32_t width = argc >= 1u ? tape_bits_width(cc, args->type, cls, &is_signed) : 0u;
    const uint32_t second_class = argc == 2u ? tape_cc_decay(cc, args + 1) : TAPE_CLASS_VOID;
    // clzg's and ctzg's second argument promotes to int; a rotation's count is any integer.
    const uint32_t promoted = BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U8) |
                              BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I16) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U16) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I32);
    const uint32_t counts = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT);
    const bool second_ok = argc < 2u || (fallback ? tape_class_in(second_class, promoted) : tape_class_in(second_class, counts));
    const bool swap_ok = id != CBUILTIN_BSWAPG || width == 1u || width == 8u || width % 16u == 0;
    const bool constant = argc >= 1u && args[0].kind == TAPE_VALUE_IMM && (argc < 2u || args[1].kind == TAPE_VALUE_IMM);
    if (argc < least || argc > most || width == 0 || !second_ok || (is_signed && !any_sign) || (stdc && cls == TAPE_CLASS_BOOL) || !swap_ok)
    {
        tape_cc_bail(cc, "a generic bit builtin of an operand clang refuses, or another count of arguments");
    }
    else if (constant && (width > 64u || (argc == 2u && tape_class_in(second_class, BUSTER_TAPE_CLASSES_WIDE128))))
    {
        tape_cc_bail(cc, "a generic bit builtin of constants past 64 bits, which clang folds and the path doesn't");
    }
    else if (constant)
    {
        const int64_t own = cls == TAPE_CLASS_BITINT ? tape_bitint_normalize_imm(args->imm, width, is_signed) : tape_imm_normalize(cls, args->imm);
        const unsigned __int128 x = (unsigned __int128)(uint64_t)own & tape_bits_mask_of(width);
        int64_t second = 0;
        if (argc == 2u)
        {
            second = second_class == TAPE_CLASS_BITINT ? tape_bitint_normalize_imm(args[1].imm, tape_bitint_width(cc, args[1].type), tape_bitint_signed(cc, args[1].type))
                                                       : tape_imm_normalize(second_class, args[1].imm);
        }
        unsigned __int128 folded = 0;
        if (!tape_bits_fold(id, width, x, (__int128)second, argc == 2u, &folded))
        {
            tape_cc_bail(cc, "a count of a zero clang leaves undefined (clzg or ctzg without their second argument, clzs, ctzs)");
        }
        else if (same_type)
        {
            const uint32_t type = tape_cc_unqualified(args->type);
            const int64_t bits = (int64_t)(uint64_t)(folded & tape_bits_mask_of(width));
            const int64_t imm = cls == TAPE_CLASS_BITINT ? tape_bitint_normalize_imm(bits, width, is_signed) : tape_imm_normalize(cls, bits);
            result = (TapeValue){ .type = type, .kind = TAPE_VALUE_IMM, .imm = imm };
        }
        else
        {
            const uint32_t type = id == CBUILTIN_STDC_HAS_SINGLE_BIT ? BUSTER_TAPE_T_BOOL : (stdc ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_INT);
            result = (TapeValue){ .type = type, .kind = TAPE_VALUE_IMM, .imm = (int64_t)(int32_t)(uint32_t)folded };
        }
        args[0].kind = TAPE_VALUE_VOID;
        args[argc - 1u].kind = TAPE_VALUE_VOID;
    }
    else if (cc->constant != 0)
    {
        tape_cc_bail(cc, "a generic bit builtin of a value in a constant expression");
    }
    else
    {
        // A rotation's count into rcx first, and clzg's and ctzg's fallback into a register of its own.
        uint32_t fallback_reg = BUSTER_TAPE_BITINT_NO_REGISTER;
        if (rotate)
        {
            tape_bits_rotation_count(cc, args + 1, second_class, width);
        }
        else if (argc == 2u)
        {
            if (args[1].kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, args + 1);
            }
            fallback_reg = tape_cc_gp_alloc(cc);
            tape_cc_load_into(cc, args + 1, second_class, TAPE_CLASS_I64, fallback_reg);
            args[1].kind = TAPE_VALUE_VOID;
        }
        TapeBits bits;
        tape_bits_load(cc, args, cls, width, is_signed, &bits);
        if (same_type)
        {
            const uint32_t type = tape_cc_unqualified(args->type);
            tape_bits_same_type(cc, id, &bits);
            if (is_signed)
            {
                // (A signed operand's bits, bitreverseg's and bswapg's, extended by its sign.)
                tape_bitint_normalize(cc, bits.wide ? bits.hi : bits.lo, bits.wide ? width - 64u : width, true);
            }
            if (bits.wide)
            {
                const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, bits.lo, TAPE_RBP, slot);
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, bits.hi, TAPE_RBP, slot + 8);
                cc->gp_free |= ((1u << bits.lo) | (1u << bits.hi)) & BUSTER_TAPE_GP_TEMPS;
                result = (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
            }
            else
            {
                result = (TapeValue){ .type = type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)bits.lo };
            }
        }
        else
        {
            const uint32_t dst = tape_cc_gp_alloc(cc);
            tape_bits_count(cc, id, &bits, dst, fallback_reg);
            cc->gp_free |= ((1u << bits.lo) | (bits.wide ? 1u << bits.hi : 0u)) & BUSTER_TAPE_GP_TEMPS;
            if (fallback_reg != BUSTER_TAPE_BITINT_NO_REGISTER)
            {
                cc->gp_free |= (1u << fallback_reg) & BUSTER_TAPE_GP_TEMPS;
            }
            const uint32_t type = id == CBUILTIN_STDC_HAS_SINGLE_BIT ? BUSTER_TAPE_T_BOOL : (stdc ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_INT);
            result = (TapeValue){ .type = type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)dst };
        }
        args[0].kind = TAPE_VALUE_VOID;
    }
    return result;
}

#endif
