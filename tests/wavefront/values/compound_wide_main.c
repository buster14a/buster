// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of compound_wide.c's functions; the values suite builds this with clang.
#include <stdio.h>

typedef __int128 S;
typedef unsigned __int128 U;
typedef _Bool b1;
typedef signed char i8;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned u32;
typedef unsigned long u64;

struct Fields
{
    unsigned pad : 3;
    b1 flag : 1;
    int narrow : 7;
    unsigned mid : 13;
    long wide : 40;
    b1 whole;
};

// The right operands: low half zero, low half one, only low bits, negative.
static const S wide_values[] = { (S)5 << 70, ((S)3 << 64) + 1, 7, -((S)9 << 66) + 2, -3 };
static const long long_values[] = { 1L << 32, (1L << 32) + 1, 7, -(3L << 33), -1 };
static const int objects[] = { 0, 1, 9, -5 };
// An unsigned 64-bit object gets no huge value, whose product with a wide operand would overflow.
#define OBJECT(T, I) ((T)-1 > 0 ? objects[I] & 0xff : objects[I])

#define ONE(NAME, T, R, VALUES) \
    u64 NAME##_pointer(T* p, R r); \
    u64 NAME##_parameter(T t, R r); \
    u64 NAME##_local(T t, const R* r); \
    u64 NAME##_operand(T* p, R r, u64 a, u64 c); \
    static void run_##NAME(void) \
    { \
        for (int i = 0; i < 4; i += 1) \
        { \
            for (int j = 0; j < 5; j += 1) \
            { \
                T t = (T)OBJECT(T, i); \
                T pair[2] = { t, (T)1 }; \
                const R r = (R)VALUES[j]; \
                const u64 pointer = NAME##_pointer(&t, r); \
                printf(#NAME " %d %d: %lx %lx", i, j, pointer, NAME##_parameter((T)OBJECT(T, i), r)); \
                printf(" %lx", NAME##_local((T)OBJECT(T, i), &r)); \
                printf(" %lx", NAME##_operand(pair, r, 12, 34)); \
                printf(" %ld %ld\n", (long)pair[0], (long)pair[1]); \
            } \
        } \
    }

#define OPS(NAME, T, R, VALUES) \
    ONE(NAME##_add, T, R, VALUES) ONE(NAME##_sub, T, R, VALUES) ONE(NAME##_mul, T, R, VALUES) ONE(NAME##_div, T, R, VALUES) \
    ONE(NAME##_mod, T, R, VALUES) ONE(NAME##_and, T, R, VALUES) ONE(NAME##_or, T, R, VALUES) ONE(NAME##_xor, T, R, VALUES) \
    static void run_##NAME(void) \
    { \
        run_##NAME##_add(); \
        run_##NAME##_sub(); \
        run_##NAME##_mul(); \
        run_##NAME##_div(); \
        run_##NAME##_mod(); \
        run_##NAME##_and(); \
        run_##NAME##_or(); \
        run_##NAME##_xor(); \
    }

#define TARGETS(NAME, R) \
    OPS(NAME##_b1, b1, R, wide_values) OPS(NAME##_i8, i8, R, wide_values) OPS(NAME##_u8, u8, R, wide_values) \
    OPS(NAME##_i16, short, R, wide_values) OPS(NAME##_u16, u16, R, wide_values) OPS(NAME##_i32, int, R, wide_values) \
    OPS(NAME##_u32, u32, R, wide_values) OPS(NAME##_i64, long, R, wide_values) OPS(NAME##_u64, u64, R, wide_values) \
    static void run_##NAME(void) \
    { \
        run_##NAME##_b1(); \
        run_##NAME##_i8(); \
        run_##NAME##_u8(); \
        run_##NAME##_i16(); \
        run_##NAME##_u16(); \
        run_##NAME##_i32(); \
        run_##NAME##_u32(); \
        run_##NAME##_i64(); \
        run_##NAME##_u64(); \
    }

TARGETS(s, S)
TARGETS(u, U)
OPS(l_b1, b1, long, long_values)
OPS(ul_b1, b1, u64, long_values)

void field_div(struct Fields* f, S r, long* out);
void field_mod(struct Fields* f, U r, long* out);
void field_add(struct Fields* f, S r, long* out);
void field_or(struct Fields* f, long r, long* out);
void field_xor(struct Fields* f, u64 r, long* out);
int constants(int i, long l);
int any_bit(const u64* v, int n, u64 mask);

// Quotients and remainders of unsigned objects with the top bit set, which the common type keeps positive: by small signed
// operands of both signs, by unsigned ones, and by wide ones.
static const u64 large_objects[] = { ~0ul, 1ul << 63, (1ul << 63) + 12345, 0xfedcba9876543210 };
static const S divisors[] = { 3, -3, 1, -1, 1000003, -1000003, (S)1 << 63, -((S)1 << 63), ((S)1 << 64) - 1, (S)1 << 64 };

#define LARGE(NAME, T, R) \
    do \
    { \
        T t = (T)(sizeof(T) == 8 ? large_objects[i] : large_objects[i] | 0x80000000u); \
        T pair[2] = { t, (T)(t - 1) }; \
        const T start = t; \
        const R r = (R)divisors[j]; \
        const u64 pointer = NAME##_pointer(&t, r); \
        printf(#NAME " large %d %d: %lx %lx %lx", i, j, pointer, NAME##_parameter(start, r), NAME##_local(start, &r)); \
        printf(" %lx", NAME##_operand(pair, r, 12, 34)); \
        printf(" %lx %lx\n", (u64)pair[0], (u64)pair[1]); \
    } while (0)

static void run_large(void)
{
    for (int i = 0; i < 4; i += 1)
    {
        for (int j = 0; j < 10; j += 1)
        {
            LARGE(s_u64_div, u64, S);
            LARGE(s_u64_mod, u64, S);
            LARGE(u_u64_div, u64, U);
            LARGE(u_u64_mod, u64, U);
            LARGE(s_u32_div, u32, S);
            LARGE(s_u32_mod, u32, S);
            LARGE(u_u32_div, u32, U);
            LARGE(u_u32_mod, u32, U);
        }
    }
}

#define FIELD(NAME, VALUE) \
    do \
    { \
        struct Fields f = { 5, i & 1, -21, 4097, -77777777777, 1 }; \
        long out[5]; \
        NAME(&f, VALUE, out); \
        printf(#NAME " %d: %d %d %d %d %ld %d", i, f.pad, f.flag, f.narrow, f.mid, (long)f.wide, f.whole); \
        printf(" %ld %ld %ld %ld %ld\n", out[0], out[1], out[2], out[3], out[4]); \
    } while (0)

int main(void)
{
    run_s();
    run_u();
    run_l_b1();
    run_ul_b1();
    run_large();
    for (int i = 0; i < 5; i += 1)
    {
        FIELD(field_div, wide_values[i]);
        FIELD(field_mod, (U)wide_values[i]);
        FIELD(field_add, wide_values[i]);
        FIELD(field_or, long_values[i]);
        FIELD(field_xor, (u64)long_values[i]);
    }
    const u64 v[3] = { 1ul << 63, 1ul << 63, 1ul << 63 };
    const u64 w[3] = { 0, 1ul << 40, 2 };
    printf("constants %d %d\n", constants(9, -7), constants(-9, 7));
    printf("any_bit %d %d %d %d\n", any_bit(v, 3, ~0ul), any_bit(v, 3, 1), any_bit(w, 3, 1ul << 40), any_bit(w, 3, 2));
    return 0;
}
