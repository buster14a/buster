// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// 64-bit, unsigned, and sub-32 IMM op IMM constant folding, 64-bit literal immediate packing, constant index
// displacements, and constant bitfield stores (#5309). Every function's result must match clang -O0 bit for bit.
#include <limits.h>
#include <stdint.h>

typedef struct
{
    long a;
    long b;
    int c;
    int d;
} FoldS24;

typedef struct
{
    unsigned int a : 3;
    int b : 5;
    unsigned int c : 8;
    unsigned int d : 16;
} FoldBf32;

typedef struct
{
    unsigned short lo : 5;
    signed short mid : 6;
    unsigned short hi : 5;
} FoldBf16;

typedef struct
{
    unsigned char x : 2;
    signed char y : 3;
    unsigned char z : 3;
} FoldBf8;

enum
{
    FOLD_K0 = 0,
    FOLD_K4 = 4,
    FOLD_KM1 = -1,
    FOLD_K_WIDE = 89478486
};

static int fold_tab[74];

// 1. sizeof 64-bit constant expressions (must fold with zero runtime div/mul/sub/cmp)
uint64_t f_sizeof_div(void)
{
    return sizeof(fold_tab) / sizeof(fold_tab[0]);
}

uint64_t f_sizeof_mul(void)
{
    return sizeof(int) * 4;
}

uint64_t f_sizeof_chain(void)
{
    return sizeof(FoldS24) * 3 + sizeof(double) - sizeof(int);
}

uint64_t f_sizeof_underflow(void)
{
    return sizeof(int) - sizeof(double);
}

uint64_t f_sizeof_mod_shift(void)
{
    return (sizeof(FoldS24) % 5) + (sizeof(FoldS24) << 2) + (sizeof(FoldS24) >> 1);
}

int f_sizeof_cmps(void)
{
    int r = 0;
    r |= (sizeof(FoldS24) > sizeof(int)) << 0;
    r |= (sizeof(int) > sizeof(FoldS24)) << 1;
    r |= (sizeof(int) == 4) << 2;
    r |= (sizeof(FoldS24) != 16) << 3;
    r |= (sizeof(int) - sizeof(double) > 100u) << 4;
    return r;
}

// 2. 64-bit literal arithmetic, shifts, unary -/~, and non-disp32 materialization (1ULL << 40, etc.)
int64_t f_long_mod(void)
{
    return 296L % 7L;
}

int64_t f_long_div_signs(void)
{
    int64_t a = 296L / 7L;
    int64_t b = (-296L) / 7L;
    int64_t c = (-296L) % 7L;
    int64_t d = 296L / (-7L);
    int64_t e = 296L % (-7L);
    return a * 10000L + b * 1000L + c * 100L + d * 10L + e;
}

uint64_t f_shl_40(void)
{
    return 1ULL << 40;
}

uint64_t f_shl_40_or(void)
{
    return (1ULL << 40) | (1ULL << 31) | (1ULL << 3);
}

uint64_t f_shl_31_63(void)
{
    uint64_t a = 1ULL << 31;
    uint64_t b = 1ULL << 63;
    int64_t c = 1LL << 62;
    return a ^ b ^ (uint64_t)c;
}

uint64_t f_shr_unsigned(void)
{
    uint64_t a = (~0ULL) >> 40;
    uint64_t b = (~0ULL) >> 32;
    uint64_t c = (~0ULL) >> 1;
    uint64_t d = (~0ULL) >> 0;
    uint64_t e = 0xffffffffffffffffULL >> 32;
    return a ^ (b << 5) ^ c ^ d ^ (e << 1);
}

int64_t f_shr_signed(void)
{
    int64_t a = (-1LL) >> 40;
    int64_t b = (-16LL) >> 2;
    int64_t c = (-16LL) >> 0;
    int64_t d = (-1000L) >> 3;
    int64_t e = (1000L) >> 3;
    return a + b * 10L + c * 100L + d * 1000L + e * 10000L;
}

uint64_t f_unary_64(void)
{
    uint64_t a = ~0ULL;
    uint64_t b = ~7ULL;
    int64_t c = -1LL;
    uint64_t d = -1ULL;
    int64_t e = -(int64_t)(-2147483647 - 1);
    return (a & b) ^ (uint64_t)c ^ d ^ (uint64_t)e;
}

// 3. C17 usual arithmetic conversions and unsigned bit-31 packing traps
int64_t f_u32_plus_0l_div_2l(void)
{
    return (0xffffffffU + 0L) / 2L;
}

int f_u64_bit31_cmp(void)
{
    int r = 0;
    r |= (0xffffffffUL > 0L) << 0;
    r |= (0x80000000UL > 0L) << 1;
    r |= (0xffffffffU > -1L) << 2;
    r |= (-1 < 0ULL) << 3;
    r |= (-1L < 0UL) << 4;
    r |= (-1 < 0L) << 5;
    r |= (-1 < 1U) << 6;
    r |= (-1 < 1) << 7;
    r |= (~0ULL < 1ULL) << 8;
    r |= ((int64_t)(~0ULL) < 1LL) << 9;
    r |= (0xffffffffffffffffULL == ~0ULL) << 10;
    return r;
}

int64_t f_u32_consumers(int64_t x, int cond)
{
    int64_t a = x + 0xffffffffU;
    int64_t b = (x == 0xffffffffU) ? 100L : 200L;
    int64_t c = (x * 10L) / 0xffffffffU;
    int64_t d = x;
    d += 0xffffffffU;
    int64_t e = 0xffffffffU;
    int64_t f = cond ? 0xffffffffU : 1LL;
    int64_t g = cond ? 1LL : 0xffffffffU;
    return a + b + c + d + e + f + g;
}

uint64_t f_u64_neg_disp_consumers(uint64_t x, int cond)
{
    int64_t a = (int64_t)(~0ULL);
    uint32_t b = (uint32_t)(~0ULL);
    uint64_t c = x + (~0ULL);
    uint64_t d = (x == ~0ULL) ? 11ULL : 22ULL;
    uint64_t e = x & (~7ULL);
    uint64_t f = cond ? (~0ULL) : 1ULL;
    uint64_t g = cond ? 1ULL : (~0ULL);
    return (uint64_t)a + (uint64_t)b + c + d + e + f + g;
}

// 4. int32_t overflow into int64_t vs 32-bit wraparound
int64_t f_i32_overflow_to_i64(void)
{
    int64_t a = 0x40000000L * 4L;
    int64_t b = 2000000000L + 2000000000L;
    int64_t c = (int64_t)0x7fffffff + 1;
    int64_t d = (int64_t)(-2147483647 - 1) * (-1L);
    int64_t e = 1000000LL * 1000000LL;
    return a + b + c + d + e;
}

uint32_t f_u32_fold(void)
{
    uint32_t a = 0x7fffffffU + 1U;
    uint32_t b = 1U << 31;
    uint32_t c = 0xffffffffU / 2U;
    uint32_t d = 0xffffffffU % 7U;
    uint32_t e = 0x80000000U >> 1;
    return a ^ b ^ c ^ (d << 4) ^ e;
}

// 5. Sub-32 integer promotions and shift promoted-left-type preservation
int f_sub32_and_shift_types(void)
{
    int a = (unsigned char)255 + (unsigned char)1;
    int b = ((signed char)-2) >> 1;
    int c = ((unsigned char)0xfe) >> 1;
    int d = ((unsigned short)0xffff < -1);
    int e = (_Bool)1 + (_Bool)1;
    int f = ((unsigned char)200) * ((unsigned char)200);
    int g = (-2) >> 1U;
    int h = (-2) >> 1ULL;
    int sz = (int)(sizeof(1 << 2ULL) + sizeof(1U << 2L) * 10 + sizeof(1ULL << 2) * 100 + sizeof((signed char)1 << 2ULL) * 1000);
    return a + b * 3 + c * 5 + d * 7 + e * 11 + f + g * 13 + h * 17 + sz;
}

// 6. Compile-time UB guards (untaken branches: div/mod by 0, INT64_MIN/-1, INT32_MIN/-1, negative & >=width shifts)
int64_t f_ub_guards(int cond)
{
    int64_t r = 0;
    r += (0 ? (1 / 0) : 7);
    r += (0 ? (1L / 0L) : 9L);
    r += (0 ? (1ULL % 0ULL) : 11ULL);
    r += (cond ? (100L / 0L) : 42L);
    r += (cond ? (INT64_MIN / -1L) : 13L);
    r += (cond ? (INT64_MIN % -1L) : 14L);
    r += (cond ? (INT32_MIN / -1) : 15);
    r += (cond ? (INT32_MIN % -1) : 16);
    r += (cond ? (((long)1 << 63) / -1L) : 17L);
    r += (cond ? (1 << -1) : 21);
    r += (cond ? (1 << 32) : 22);
    r += (cond ? (1LL << -1) : 23L);
    r += (cond ? (1ULL << 64) : 24ULL);
    r += (cond ? (1 >> 32) : 25);
    r += (cond ? (1ULL >> -1) : 26ULL);
    return r;
}

// 7. Pointer immediate guard (must scale by pointee size, never fold as integer add!)
int64_t f_ptr_imm_guard(void)
{
    int64_t a = (int64_t)(uintptr_t)((int*)0 + 1);
    int64_t b = (int64_t)(uintptr_t)((FoldS24*)0 + 3);
    int64_t c = ((void*)0 == (void*)0) ? 1000L : 0L;
    int64_t d = ((void*)0 != (void*)0) ? 2000L : 0L;
    return a + b * 10L + c + d;
}

// 8. Constant index folding (enum, negative, arithmetic expr, side effects, wide #5310 boundary)
int f_idx_enum(const FoldS24* p)
{
    return p[FOLD_K4].c;
}

long f_idx_neg(const FoldS24* p)
{
    return p[-1].a + p[FOLD_KM1].b;
}

int f_idx_expr(const FoldS24* p)
{
    return p[FOLD_K4 - 2].c + p[sizeof(int) / sizeof(int)].d;
}

static int fold_bump(int* hits)
{
    *hits += 1;
    return 99;
}

int f_idx_side_effect(const FoldS24* p, int* hits)
{
    return p[(fold_bump(hits), FOLD_K4)].c + p[(fold_bump(hits), -1)].d;
}

int64_t f_idx_wide_const(FoldS24* p, char* cp)
{
    int64_t a = (int64_t)((uintptr_t)&p[FOLD_K_WIDE] - (uintptr_t)p);
    int64_t b = (int64_t)((uintptr_t)&p[FOLD_K4 * 22369622] - (uintptr_t)p);
    int64_t c = (int64_t)((uintptr_t)&cp[0xffffffffU] - (uintptr_t)cp);
    return a ^ b ^ c;
}

int f_idx_stack_arr(int base)
{
    int a[8];
    for (int i = 0; i < 8; i += 1)
    {
        a[i] = base + i * 10;
    }
    return a[FOLD_K0] + a[FOLD_K4] + a[FOLD_K4 - 1] + a[sizeof(int) + 1];
}

// 9. Constant bitfield stores (plain & volatile, neighbor preservation, assignment return values)
int f_bf_const(FoldBf32* p)
{
    int r1 = (p->a = 5);
    int r2 = (p->b = -5);
    int r3 = (p->c = 0xab);
    int r4 = (p->d = 0x1234);
    int r5 = (p->b = 17);
    int r6 = (p->a = 0);
    return r1 + r2 * 10 + r3 * 100 + r4 + r5 * 7 + r6;
}

int f_bf_volatile(volatile FoldBf32* p, volatile FoldBf16* q, volatile FoldBf8* s)
{
    int r1 = (p->b = -13);
    int r2 = (p->c = 0x5a);
    int r3 = (q->mid = -19);
    int r4 = (q->lo = 29);
    int r5 = (s->y = -3);
    int r6 = (s->x = 3);
    return r1 + r2 * 10 + r3 * 100 + r4 * 1000 + r5 * 10000 + r6;
}
