// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_convertvector between vectors of one count of elements (the intrinsic headers'
// _mm256_cvtepu8_epi16, _mm512_cvtepu32_epi64 and the like in the tape path's own sources), each element converted as
// C converts a scalar: integers extended by their sign or truncated, integers to floating elements and back (truncated
// toward zero), floats to doubles and back, and between elements of one size and kind, their bits kept. Each result's
// elements are mixed into run's value, clang -O0's.
typedef signed char I8x16 __attribute__((vector_size(16)));
typedef unsigned char U8x16 __attribute__((vector_size(16)));
typedef short I16x16 __attribute__((vector_size(32)));
typedef unsigned short U16x16 __attribute__((vector_size(32)));
typedef int I32x4 __attribute__((vector_size(16)));
typedef int I32x8 __attribute__((vector_size(32)));
typedef unsigned U32x4 __attribute__((vector_size(16)));
typedef unsigned U32x8 __attribute__((vector_size(32)));
typedef unsigned U32x16 __attribute__((vector_size(64)));
typedef short I16x8 __attribute__((vector_size(16)));
typedef long long I64x4 __attribute__((vector_size(32)));
typedef long long I64x8 __attribute__((vector_size(64)));
typedef unsigned long long U64x8 __attribute__((vector_size(64)));
typedef float F32x4 __attribute__((vector_size(16)));
typedef float F32x8 __attribute__((vector_size(32)));
typedef float F32x16 __attribute__((vector_size(64)));
typedef double F64x2 __attribute__((vector_size(16)));
typedef double F64x4 __attribute__((vector_size(32)));
typedef double F64x8 __attribute__((vector_size(64)));

// a of type T, `n` elements of type E each `base` plus the generator's next bits over `scale` (which keep a floating
// one's value in range of the result's type); r = __builtin_convertvector(a, R), each element's bits mixed into h.
#define CONVERT(T, E, n, R, RE, scale) CONVERT_FROM(T, E, n, R, RE, scale, 0)
#define CONVERT_FROM(T, E, n, R, RE, scale, base)                                                 \
    do                                                                                            \
    {                                                                                             \
        T a;                                                                                      \
        for (int i = 0; i < (n); i += 1)                                                          \
        {                                                                                         \
            s = s * 6364136223846793005ull + 1442695040888963407ull;                              \
            a[i] = (E)((base) + (long long)(s >> 9) / (scale));                                   \
        }                                                                                         \
        R r = __builtin_convertvector(a, R);                                                      \
        for (int i = 0; i < (n); i += 1)                                                          \
        {                                                                                         \
            union { RE e; unsigned long long bits; } u;                                           \
            u.bits = 0;                                                                           \
            u.e = r[i];                                                                           \
            h = h * 1000003u ^ u.bits;                                                            \
        }                                                                                         \
    } while (0)

// The intrinsic headers' conversions of a vector's low elements, fewer than 16 bytes of them, in the headers' form
// (_mm512_cvtepu8_epi64, _mm_cvtepi8_epi32, _mm256_cvtepi16_epi64, _mm_cvtepi32_pd, a function a unit's headers bring
// binds the vector builtins): __builtin_convertvector(__builtin_shufflevector(a, b, 0, 1, ...), R), b a or another
// vector of a's type, whose elements aren't read.
static __inline__ I64x8 __attribute__((__always_inline__, __nodebug__)) low_u8_i64(U8x16 a, U8x16 b)
{
    (void)b;
    return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1, 2, 3, 4, 5, 6, 7), I64x8);
}

static __inline__ I32x4 __attribute__((__always_inline__, __nodebug__)) low_i8_i32(I8x16 a, I8x16 b)
{
    (void)b;
    return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1, 2, 3), I32x4);
}

static __inline__ I64x4 __attribute__((__always_inline__, __nodebug__)) low_i16_i64(I16x8 a, I16x8 b)
{
    return __builtin_convertvector(__builtin_shufflevector(a, b, 0, 1, 2, 3), I64x4);
}

static __inline__ F64x2 __attribute__((__always_inline__, __nodebug__)) low_i32_f64(I32x4 a, I32x4 b)
{
    (void)b;
    return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1), F64x2);
}

static __inline__ F32x8 __attribute__((__always_inline__, __nodebug__)) low_u8_f32(U8x16 a, U8x16 b)
{
    (void)b;
    return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1, 2, 3, 4, 5, 6, 7), F32x8);
}

static __inline__ F64x2 __attribute__((__always_inline__, __nodebug__)) low_wide_i32_f64(I32x8 a, I32x8 b)
{
    return __builtin_convertvector(__builtin_shufflevector(a, b, 0, 1), F64x2);
}

// r = f(a, c) of `m` elements of a and c of type T, each mixed into h as above.
#define PREFIX(T, E, m, R, RE, n, f)                                                              \
    do                                                                                            \
    {                                                                                             \
        T a;                                                                                      \
        T c;                                                                                      \
        for (int i = 0; i < (m); i += 1)                                                          \
        {                                                                                         \
            s = s * 6364136223846793005ull + 1442695040888963407ull;                              \
            a[i] = (E)(s >> 9);                                                                   \
            c[i] = (E)(s >> 3);                                                                   \
        }                                                                                         \
        R r = f(a, c);                                                                            \
        for (int i = 0; i < (n); i += 1)                                                          \
        {                                                                                         \
            union { RE e; unsigned long long bits; } u;                                           \
            u.bits = 0;                                                                           \
            u.e = r[i];                                                                           \
            h = h * 1000003u ^ u.bits;                                                            \
        }                                                                                         \
    } while (0)

long run(long x)
{
    unsigned long long s = (unsigned long long)x * 0x9e3779b97f4a7c15ull;
    unsigned long long h = 0;
    CONVERT(U8x16, unsigned char, 16, I16x16, short, 1);
    CONVERT(I8x16, signed char, 16, I16x16, short, 1);
    CONVERT(I8x16, signed char, 16, U16x16, unsigned short, 1);
    CONVERT(I32x8, int, 8, I64x8, long long, 1);
    CONVERT(U32x8, unsigned, 8, I64x8, long long, 1);
    CONVERT(I16x16, short, 16, I8x16, signed char, 1);
    CONVERT(I64x4, long long, 4, I32x4, int, 1);
    CONVERT(I32x4, int, 4, U32x4, unsigned, 1);
    CONVERT(I32x4, int, 4, F32x4, float, 1);
    CONVERT(U32x16, unsigned, 16, F32x16, float, 1);
    CONVERT(F32x8, float, 8, I32x8, int, 33554432);
    CONVERT(F32x4, float, 4, F64x4, double, 3);
    CONVERT(F64x4, double, 4, F32x4, float, 7);
    CONVERT(F64x8, double, 8, U64x8, unsigned long long, 1);
    CONVERT(F64x8, double, 8, I64x8, long long, -5);
    CONVERT(F32x4, float, 4, F32x4, float, 9);
    // Unsigned elements past the signed ones' range, whose instructions are their own.
    CONVERT_FROM(F32x8, float, 8, U32x8, unsigned, 33554432, 2147483648.0);
    CONVERT_FROM(F64x8, double, 8, U64x8, unsigned long long, 1, 9223372036854775808.0);
    CONVERT_FROM(U64x8, unsigned long long, 8, F64x8, double, 1, 0x8000000000000000ull);
    // Between elements of one size and kind at 32 and 64 bytes, and an element of a result no object holds, at its
    // type (its sign), which clang doesn't know.
    CONVERT(I64x8, long long, 8, U64x8, unsigned long long, -1);
    CONVERT(F64x4, double, 4, F64x4, double, 3);
    PREFIX(U8x16, unsigned char, 16, I64x8, long long, 8, low_u8_i64);
    PREFIX(I8x16, signed char, 16, I32x4, int, 4, low_i8_i32);
    PREFIX(I16x8, short, 8, I64x4, long long, 4, low_i16_i64);
    PREFIX(I32x4, int, 4, F64x2, double, 2, low_i32_f64);
    PREFIX(U8x16, unsigned char, 16, F32x8, float, 8, low_u8_f32);
    PREFIX(I32x8, int, 8, F64x2, double, 2, low_wide_i32_f64);
    I32x4 v = { (int)x, 2, 3, 4 };
    h = h * 1000003u ^ (unsigned long long)__builtin_convertvector(v, U32x4)[0];
    return (long)(h >> 1);
}
