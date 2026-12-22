// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for fold64.c (#5309): prints every result so the values suite compares wavefront against clang -O0.
#include <stdint.h>
#include <stdio.h>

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

uint64_t f_sizeof_div(void);
uint64_t f_sizeof_mul(void);
uint64_t f_sizeof_chain(void);
uint64_t f_sizeof_underflow(void);
uint64_t f_sizeof_mod_shift(void);
int f_sizeof_cmps(void);
int64_t f_long_mod(void);
int64_t f_long_div_signs(void);
uint64_t f_shl_40(void);
uint64_t f_shl_40_or(void);
uint64_t f_shl_31_63(void);
uint64_t f_shr_unsigned(void);
int64_t f_shr_signed(void);
uint64_t f_unary_64(void);
int64_t f_u32_plus_0l_div_2l(void);
int f_u64_bit31_cmp(void);
int64_t f_u32_consumers(int64_t x, int cond);
uint64_t f_u64_neg_disp_consumers(uint64_t x, int cond);
int64_t f_i32_overflow_to_i64(void);
uint32_t f_u32_fold(void);
int f_sub32_and_shift_types(void);
int64_t f_ub_guards(int cond);
int64_t f_ptr_imm_guard(void);
int f_idx_enum(const FoldS24* p);
long f_idx_neg(const FoldS24* p);
int f_idx_expr(const FoldS24* p);
int f_idx_side_effect(const FoldS24* p, int* hits);
int64_t f_idx_wide_const(FoldS24* p, char* cp);
int f_idx_stack_arr(int base);
int f_bf_const(FoldBf32* p);
int f_bf_volatile(volatile FoldBf32* p, volatile FoldBf16* q, volatile FoldBf8* s);

int main(void)
{
    printf("sizeof_div %llu\n", (unsigned long long)f_sizeof_div());
    printf("sizeof_mul %llu\n", (unsigned long long)f_sizeof_mul());
    printf("sizeof_chain %llu\n", (unsigned long long)f_sizeof_chain());
    printf("sizeof_underflow %llx\n", (unsigned long long)f_sizeof_underflow());
    printf("sizeof_mod_shift %llu\n", (unsigned long long)f_sizeof_mod_shift());
    printf("sizeof_cmps %#x\n", f_sizeof_cmps());
    printf("long_mod %lld\n", (long long)f_long_mod());
    printf("long_div_signs %lld\n", (long long)f_long_div_signs());
    printf("shl_40 %llx\n", (unsigned long long)f_shl_40());
    printf("shl_40_or %llx\n", (unsigned long long)f_shl_40_or());
    printf("shl_31_63 %llx\n", (unsigned long long)f_shl_31_63());
    printf("shr_unsigned %llx\n", (unsigned long long)f_shr_unsigned());
    printf("shr_signed %lld\n", (long long)f_shr_signed());
    printf("unary_64 %llx\n", (unsigned long long)f_unary_64());
    printf("u32_plus_0l_div_2l %lld\n", (long long)f_u32_plus_0l_div_2l());
    printf("u64_bit31_cmp %#x\n", f_u64_bit31_cmp());
    printf("u32_consumers_0 %lld\n", (long long)f_u32_consumers(0x100000000LL, 0));
    printf("u32_consumers_1 %lld\n", (long long)f_u32_consumers(0xffffffffLL, 1));
    printf("u64_neg_0 %llx\n", (unsigned long long)f_u64_neg_disp_consumers(0x123456789ULL, 0));
    printf("u64_neg_1 %llx\n", (unsigned long long)f_u64_neg_disp_consumers(~0ULL, 1));
    printf("i32_overflow_to_i64 %lld\n", (long long)f_i32_overflow_to_i64());
    printf("u32_fold %x\n", (unsigned)f_u32_fold());
    printf("sub32_and_shift_types %d\n", f_sub32_and_shift_types());
    printf("ub_guards %lld\n", (long long)f_ub_guards(0));
    printf("ptr_imm_guard %lld\n", (long long)f_ptr_imm_guard());

    FoldS24 arr[8];
    for (int i = 0; i < 8; i += 1)
    {
        arr[i].a = (long)(i + 1) * 100L;
        arr[i].b = (long)(i + 1) * 10L;
        arr[i].c = (i + 1) * 7;
        arr[i].d = (i + 1) * 13;
    }
    const FoldS24* const mid = arr + 2;
    int hits = 0;
    printf("idx_enum %d\n", f_idx_enum(mid));
    printf("idx_neg %ld\n", f_idx_neg(mid));
    printf("idx_expr %d\n", f_idx_expr(mid));
    printf("idx_side %d %d\n", f_idx_side_effect(mid, &hits), hits);
    char* const fake_base = (char*)(uintptr_t)0x400000000000u;
    printf("idx_wide %llx\n", (unsigned long long)f_idx_wide_const((FoldS24*)fake_base, fake_base));
    printf("idx_stack %d\n", f_idx_stack_arr(17));

    FoldBf32 bf32 = { 7u, -1, 0xffu, 0xffffu };
    int bfr = f_bf_const(&bf32);
    printf("bf_const %d %u %d %#x %#x\n", bfr, bf32.a, bf32.b, bf32.c, bf32.d);

    volatile FoldBf32 v32 = { 6u, 3, 0x33u, 0xbeefu };
    volatile FoldBf16 v16 = { 3u, 7, 25u };
    volatile FoldBf8 v8 = { 1u, 2, 5u };
    int vr = f_bf_volatile(&v32, &v16, &v8);
    printf("bf_vol %d %u %d %#x %#x | %u %d %u | %u %d %u\n",
           vr, v32.a, v32.b, v32.c, v32.d,
           (unsigned)v16.lo, (int)v16.mid, (unsigned)v16.hi,
           (unsigned)v8.x, (int)v8.y, (unsigned)v8.z);
    return 0;
}
