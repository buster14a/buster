// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary GCC/clang vector arithmetic coverage (#5573): integer + - * / % & | ^ << >>, unary - ~,
// comparisons and compound assignments at 8, 16, 32 and 64 bytes, scalar on both sides and vector
// shift counts; float and double + - * /, unary minus and all six comparisons at 4, 8, 16, 32 and 64
// bytes. Every operand is defined: signed arithmetic stays in range, divisors are nonzero and shift
// counts are below each lane width.

typedef signed char V8c __attribute__((vector_size(8)));
typedef union { V8c v; signed char e[8]; } U8c;
typedef unsigned char V8uc __attribute__((vector_size(8)));
typedef union { V8uc v; unsigned char e[8]; } U8uc;
typedef short V8s __attribute__((vector_size(8)));
typedef union { V8s v; short e[4]; } U8s;
typedef unsigned short V8us __attribute__((vector_size(8)));
typedef union { V8us v; unsigned short e[4]; } U8us;
typedef int V8i __attribute__((vector_size(8)));
typedef union { V8i v; int e[2]; } U8i;
typedef unsigned V8u __attribute__((vector_size(8)));
typedef union { V8u v; unsigned e[2]; } U8u;
typedef long long V8l __attribute__((vector_size(8)));
typedef union { V8l v; long long e[1]; } U8l;
typedef unsigned long long V8ul __attribute__((vector_size(8)));
typedef union { V8ul v; unsigned long long e[1]; } U8ul;
typedef signed char V16c __attribute__((vector_size(16)));
typedef union { V16c v; signed char e[16]; } U16c;
typedef unsigned char V16uc __attribute__((vector_size(16)));
typedef union { V16uc v; unsigned char e[16]; } U16uc;
typedef short V16s __attribute__((vector_size(16)));
typedef union { V16s v; short e[8]; } U16s;
typedef unsigned short V16us __attribute__((vector_size(16)));
typedef union { V16us v; unsigned short e[8]; } U16us;
typedef int V16i __attribute__((vector_size(16)));
typedef union { V16i v; int e[4]; } U16i;
typedef unsigned V16u __attribute__((vector_size(16)));
typedef union { V16u v; unsigned e[4]; } U16u;
typedef long long V16l __attribute__((vector_size(16)));
typedef union { V16l v; long long e[2]; } U16l;
typedef unsigned long long V16ul __attribute__((vector_size(16)));
typedef union { V16ul v; unsigned long long e[2]; } U16ul;
typedef signed char V32c __attribute__((vector_size(32)));
typedef union { V32c v; signed char e[32]; } U32c;
typedef unsigned char V32uc __attribute__((vector_size(32)));
typedef union { V32uc v; unsigned char e[32]; } U32uc;
typedef short V32s __attribute__((vector_size(32)));
typedef union { V32s v; short e[16]; } U32s;
typedef unsigned short V32us __attribute__((vector_size(32)));
typedef union { V32us v; unsigned short e[16]; } U32us;
typedef int V32i __attribute__((vector_size(32)));
typedef union { V32i v; int e[8]; } U32i;
typedef unsigned V32u __attribute__((vector_size(32)));
typedef union { V32u v; unsigned e[8]; } U32u;
typedef long long V32l __attribute__((vector_size(32)));
typedef union { V32l v; long long e[4]; } U32l;
typedef unsigned long long V32ul __attribute__((vector_size(32)));
typedef union { V32ul v; unsigned long long e[4]; } U32ul;
typedef signed char V64c __attribute__((vector_size(64)));
typedef union { V64c v; signed char e[64]; } U64c;
typedef unsigned char V64uc __attribute__((vector_size(64)));
typedef union { V64uc v; unsigned char e[64]; } U64uc;
typedef short V64s __attribute__((vector_size(64)));
typedef union { V64s v; short e[32]; } U64s;
typedef unsigned short V64us __attribute__((vector_size(64)));
typedef union { V64us v; unsigned short e[32]; } U64us;
typedef int V64i __attribute__((vector_size(64)));
typedef union { V64i v; int e[16]; } U64i;
typedef unsigned V64u __attribute__((vector_size(64)));
typedef union { V64u v; unsigned e[16]; } U64u;
typedef long long V64l __attribute__((vector_size(64)));
typedef union { V64l v; long long e[8]; } U64l;
typedef unsigned long long V64ul __attribute__((vector_size(64)));
typedef union { V64ul v; unsigned long long e[8]; } U64ul;

typedef int R4i __attribute__((vector_size(4)));
typedef int R8i __attribute__((vector_size(8)));
typedef int R16i __attribute__((vector_size(16)));
typedef int R32i __attribute__((vector_size(32)));
typedef int R64i __attribute__((vector_size(64)));
typedef long long R8l __attribute__((vector_size(8)));
typedef long long R16l __attribute__((vector_size(16)));
typedef long long R32l __attribute__((vector_size(32)));
typedef long long R64l __attribute__((vector_size(64)));

typedef float V4f __attribute__((vector_size(4)));
typedef union { V4f v; float e[1]; } U4f;
typedef float V8f __attribute__((vector_size(8)));
typedef union { V8f v; float e[2]; } U8f;
typedef double V8d __attribute__((vector_size(8)));
typedef union { V8d v; double e[1]; } U8d;
typedef float V16f __attribute__((vector_size(16)));
typedef union { V16f v; float e[4]; } U16f;
typedef double V16d __attribute__((vector_size(16)));
typedef union { V16d v; double e[2]; } U16d;
typedef float V32f __attribute__((vector_size(32)));
typedef union { V32f v; float e[8]; } U32f;
typedef double V32d __attribute__((vector_size(32)));
typedef union { V32d v; double e[4]; } U32d;
typedef float V64f __attribute__((vector_size(64)));
typedef union { V64f v; float e[16]; } U64f;
typedef double V64d __attribute__((vector_size(64)));
typedef union { V64d v; double e[8]; } U64d;


#define VA_INT_STORE(OFF, N) for (int i = 0; i < (N); i++) { o[((OFF) * (N)) + i] = ur.e[i]; }

#define DEFINE_INT_OPS(NAME, UT, T, N, SHL, SHR) \
void NAME(const T* a, const T* b, const T* shv, const T* lsh, T* o) \
{ \
    UT ua, ub, ush, ulsh, ur; \
    for (int i = 0; i < (N); i++) \
    { \
        ua.e[i] = a[i]; \
        ub.e[i] = b[i]; \
        ush.e[i] = shv[i]; \
        ulsh.e[i] = lsh[i]; \
    } \
    ur.v = ua.v + ub.v; VA_INT_STORE(0, N) \
    ur.v = ua.v - ub.v; VA_INT_STORE(1, N) \
    ur.v = ua.v * ub.v; VA_INT_STORE(2, N) \
    ur.v = ua.v / ub.v; VA_INT_STORE(3, N) \
    ur.v = ua.v % ub.v; VA_INT_STORE(4, N) \
    ur.v = ua.v & ub.v; VA_INT_STORE(5, N) \
    ur.v = ua.v | ub.v; VA_INT_STORE(6, N) \
    ur.v = ua.v ^ ub.v; VA_INT_STORE(7, N) \
    ur.v = ulsh.v << (SHL); VA_INT_STORE(8, N) \
    ur.v = ua.v >> (SHR); VA_INT_STORE(9, N) \
    ur.v = ulsh.v << ush.v; VA_INT_STORE(10, N) \
    ur.v = ua.v >> ush.v; VA_INT_STORE(11, N) \
    ur.v = -ua.v; VA_INT_STORE(12, N) \
    ur.v = ~ua.v; VA_INT_STORE(13, N) \
    ur.v = (ua.v < ub.v); VA_INT_STORE(14, N) \
    ur.v = (ua.v <= ub.v); VA_INT_STORE(15, N) \
    ur.v = (ua.v > ub.v); VA_INT_STORE(16, N) \
    ur.v = (ua.v >= ub.v); VA_INT_STORE(17, N) \
    ur.v = (ua.v == ub.v); VA_INT_STORE(18, N) \
    ur.v = (ua.v != ub.v); VA_INT_STORE(19, N) \
    ur.v = ua.v; ur.v += ub.v; VA_INT_STORE(20, N) \
    ur.v = ua.v; ur.v -= ub.v; VA_INT_STORE(21, N) \
    ur.v = ua.v; ur.v *= ub.v; VA_INT_STORE(22, N) \
    ur.v = ua.v; ur.v /= ub.v; VA_INT_STORE(23, N) \
    ur.v = ua.v; ur.v %= ub.v; VA_INT_STORE(24, N) \
    ur.v = ua.v; ur.v &= ub.v; VA_INT_STORE(25, N) \
    ur.v = ua.v; ur.v |= ub.v; VA_INT_STORE(26, N) \
    ur.v = ua.v; ur.v ^= ub.v; VA_INT_STORE(27, N) \
    ur.v = ulsh.v; ur.v <<= (SHL); VA_INT_STORE(28, N) \
    ur.v = ua.v; ur.v >>= (SHR); VA_INT_STORE(29, N) \
    ur.v = ulsh.v; ur.v <<= ush.v; VA_INT_STORE(30, N) \
    ur.v = ua.v; ur.v >>= ush.v; VA_INT_STORE(31, N) \
    T s = b[0]; \
    ur.v = ua.v + s; VA_INT_STORE(32, N) \
    ur.v = s + ua.v; VA_INT_STORE(33, N) \
    ur.v = ua.v - s; VA_INT_STORE(34, N) \
    ur.v = s - ua.v; VA_INT_STORE(35, N) \
    ur.v = ua.v * s; VA_INT_STORE(36, N) \
    ur.v = s * ua.v; VA_INT_STORE(37, N) \
    ur.v = ua.v / s; VA_INT_STORE(38, N) \
    ur.v = s / ua.v; VA_INT_STORE(39, N) \
    ur.v = ua.v % s; VA_INT_STORE(40, N) \
    ur.v = s % ua.v; VA_INT_STORE(41, N) \
    ur.v = ua.v & s; VA_INT_STORE(42, N) \
    ur.v = s & ua.v; VA_INT_STORE(43, N) \
    ur.v = ua.v | s; VA_INT_STORE(44, N) \
    ur.v = s | ua.v; VA_INT_STORE(45, N) \
    ur.v = ua.v ^ s; VA_INT_STORE(46, N) \
    ur.v = s ^ ua.v; VA_INT_STORE(47, N) \
    ur.v = ulsh.v << s; VA_INT_STORE(48, N) \
    ur.v = ua.v >> s; VA_INT_STORE(49, N) \
    ur.v = (ua.v < s); VA_INT_STORE(50, N) \
    ur.v = (s < ua.v); VA_INT_STORE(51, N) \
    ur.v = (ua.v > s); VA_INT_STORE(52, N) \
    ur.v = (s > ua.v); VA_INT_STORE(53, N) \
    ur.v = (ua.v == s); VA_INT_STORE(54, N) \
    ur.v = (s == ua.v); VA_INT_STORE(55, N) \
    ur.v = (ua.v != s); VA_INT_STORE(56, N) \
    ur.v = (s != ua.v); VA_INT_STORE(57, N) \
}
#define VA_INT_BANDS 58


#define VA_FLT_STORE(OFF, N, T) for (int i = 0; i < (N); i++) { o[((OFF) * (N)) + i] = (T)r[i]; }

#define DEFINE_FLOAT_OPS(NAME, UT, RT, T, N) \
void NAME(const T* a, const T* b, T* o) \
{ \
    UT ua, ub, ur; \
    RT r; \
    for (int i = 0; i < (N); i++) \
    { \
        ua.e[i] = a[i]; \
        ub.e[i] = b[i]; \
    } \
    ur.v = ua.v + ub.v; for (int i = 0; i < (N); i++) o[(0 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v - ub.v; for (int i = 0; i < (N); i++) o[(1 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v * ub.v; for (int i = 0; i < (N); i++) o[(2 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v / ub.v; for (int i = 0; i < (N); i++) o[(3 * (N)) + i] = ur.e[i]; \
    ur.v = -ua.v; for (int i = 0; i < (N); i++) o[(4 * (N)) + i] = ur.e[i]; \
    ur.v = +ua.v; for (int i = 0; i < (N); i++) o[(5 * (N)) + i] = ur.e[i]; \
    r = (ua.v < ub.v); VA_FLT_STORE(6, N, T) \
    r = (ua.v <= ub.v); VA_FLT_STORE(7, N, T) \
    r = (ua.v > ub.v); VA_FLT_STORE(8, N, T) \
    r = (ua.v >= ub.v); VA_FLT_STORE(9, N, T) \
    r = (ua.v == ub.v); VA_FLT_STORE(10, N, T) \
    r = (ua.v != ub.v); VA_FLT_STORE(11, N, T) \
    T s = b[0]; \
    ur.v = ua.v / s; for (int i = 0; i < (N); i++) o[(12 * (N)) + i] = ur.e[i]; \
    ur.v = s / ua.v; for (int i = 0; i < (N); i++) o[(13 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v + s; for (int i = 0; i < (N); i++) o[(14 * (N)) + i] = ur.e[i]; \
    ur.v = s + ua.v; for (int i = 0; i < (N); i++) o[(15 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v - s; for (int i = 0; i < (N); i++) o[(16 * (N)) + i] = ur.e[i]; \
    ur.v = s - ua.v; for (int i = 0; i < (N); i++) o[(17 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v * s; for (int i = 0; i < (N); i++) o[(18 * (N)) + i] = ur.e[i]; \
    ur.v = s * ua.v; for (int i = 0; i < (N); i++) o[(19 * (N)) + i] = ur.e[i]; \
    r = (ua.v < s); VA_FLT_STORE(20, N, T) \
    r = (s < ua.v); VA_FLT_STORE(21, N, T) \
    r = (ua.v <= s); VA_FLT_STORE(22, N, T) \
    r = (s <= ua.v); VA_FLT_STORE(23, N, T) \
    r = (ua.v > s); VA_FLT_STORE(24, N, T) \
    r = (s > ua.v); VA_FLT_STORE(25, N, T) \
    r = (ua.v >= s); VA_FLT_STORE(26, N, T) \
    r = (s >= ua.v); VA_FLT_STORE(27, N, T) \
    r = (ua.v == s); VA_FLT_STORE(28, N, T) \
    r = (s == ua.v); VA_FLT_STORE(29, N, T) \
    r = (ua.v != s); VA_FLT_STORE(30, N, T) \
    r = (s != ua.v); VA_FLT_STORE(31, N, T) \
    ur.v = ua.v; ur.v /= ub.v; for (int i = 0; i < (N); i++) o[(32 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v; ur.v /= s; for (int i = 0; i < (N); i++) o[(33 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v; ur.v += ub.v; for (int i = 0; i < (N); i++) o[(34 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v; ur.v -= ub.v; for (int i = 0; i < (N); i++) o[(35 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v; ur.v *= ub.v; for (int i = 0; i < (N); i++) o[(36 * (N)) + i] = ur.e[i]; \
    ur.v = (ua.v * ub.v + ub.v) / ua.v; for (int i = 0; i < (N); i++) o[(37 * (N)) + i] = ur.e[i]; \
    ur.v = ua.v / (ub.v + (T)1); for (int i = 0; i < (N); i++) o[(38 * (N)) + i] = ur.e[i]; \
    ur.v = (ua.v + ub.v) / (ua.v - ub.v + (T)5); for (int i = 0; i < (N); i++) o[(39 * (N)) + i] = ur.e[i]; \
}
#define VA_FLT_BANDS 40

#define DEFINE_FLOAT_NEG(NAME, UT, T, N) \
void NAME(const T* a, T* o) \
{ \
    UT ua, ur; \
    for (int i = 0; i < (N); i++) ua.e[i] = a[i]; \
    ur.v = -ua.v; \
    for (int i = 0; i < (N); i++) o[i] = ur.e[i]; \
}

#define DEFINE_FLOAT_CMP(NAME, VT, RT, T, N) \
void NAME(const T* a, const T* b, T* o) \
{ \
    VT ua, ub; \
    RT r; \
    for (int i = 0; i < (N); i++) { ua[i] = a[i]; ub[i] = b[i]; } \
    r = (ua < ub); for (int i = 0; i < (N); i++) o[0 * (N) + i] = (T)r[i]; \
    r = (ua <= ub); for (int i = 0; i < (N); i++) o[1 * (N) + i] = (T)r[i]; \
    r = (ua > ub); for (int i = 0; i < (N); i++) o[2 * (N) + i] = (T)r[i]; \
    r = (ua >= ub); for (int i = 0; i < (N); i++) o[3 * (N) + i] = (T)r[i]; \
    r = (ua == ub); for (int i = 0; i < (N); i++) o[4 * (N) + i] = (T)r[i]; \
    r = (ua != ub); for (int i = 0; i < (N); i++) o[5 * (N) + i] = (T)r[i]; \
}

DEFINE_INT_OPS(va_c8, U8c, signed char, 8, 4, 2)
DEFINE_INT_OPS(va_uc8, U8uc, unsigned char, 8, 4, 2)
DEFINE_INT_OPS(va_s8, U8s, short, 4, 4, 2)
DEFINE_INT_OPS(va_us8, U8us, unsigned short, 4, 4, 2)
DEFINE_INT_OPS(va_i8, U8i, int, 2, 4, 2)
DEFINE_INT_OPS(va_u8, U8u, unsigned, 2, 4, 2)
DEFINE_INT_OPS(va_l8, U8l, long long, 1, 4, 2)
DEFINE_INT_OPS(va_ul8, U8ul, unsigned long long, 1, 4, 2)
DEFINE_INT_OPS(va_c16, U16c, signed char, 16, 4, 2)
DEFINE_INT_OPS(va_uc16, U16uc, unsigned char, 16, 4, 2)
DEFINE_INT_OPS(va_s16, U16s, short, 8, 4, 2)
DEFINE_INT_OPS(va_us16, U16us, unsigned short, 8, 4, 2)
DEFINE_INT_OPS(va_i16, U16i, int, 4, 4, 2)
DEFINE_INT_OPS(va_u16, U16u, unsigned, 4, 4, 2)
DEFINE_INT_OPS(va_l16, U16l, long long, 2, 4, 2)
DEFINE_INT_OPS(va_ul16, U16ul, unsigned long long, 2, 4, 2)
DEFINE_INT_OPS(va_c32, U32c, signed char, 32, 4, 2)
DEFINE_INT_OPS(va_uc32, U32uc, unsigned char, 32, 4, 2)
DEFINE_INT_OPS(va_s32, U32s, short, 16, 4, 2)
DEFINE_INT_OPS(va_us32, U32us, unsigned short, 16, 4, 2)
DEFINE_INT_OPS(va_i32, U32i, int, 8, 4, 2)
DEFINE_INT_OPS(va_u32, U32u, unsigned, 8, 4, 2)
DEFINE_INT_OPS(va_l32, U32l, long long, 4, 4, 2)
DEFINE_INT_OPS(va_ul32, U32ul, unsigned long long, 4, 4, 2)
DEFINE_INT_OPS(va_c64, U64c, signed char, 64, 4, 2)
DEFINE_INT_OPS(va_uc64, U64uc, unsigned char, 64, 4, 2)
DEFINE_INT_OPS(va_s64, U64s, short, 32, 4, 2)
DEFINE_INT_OPS(va_us64, U64us, unsigned short, 32, 4, 2)
DEFINE_INT_OPS(va_i64, U64i, int, 16, 4, 2)
DEFINE_INT_OPS(va_u64, U64u, unsigned, 16, 4, 2)
DEFINE_INT_OPS(va_l64, U64l, long long, 8, 4, 2)
DEFINE_INT_OPS(va_ul64, U64ul, unsigned long long, 8, 4, 2)

DEFINE_FLOAT_OPS(va_f4_ops, U4f, R4i, float, 1)
DEFINE_FLOAT_OPS(va_f8_ops, U8f, R8i, float, 2)
DEFINE_FLOAT_OPS(va_d8_ops, U8d, R8l, double, 1)
DEFINE_FLOAT_OPS(va_f16_ops, U16f, R16i, float, 4)
DEFINE_FLOAT_OPS(va_d16_ops, U16d, R16l, double, 2)
DEFINE_FLOAT_OPS(va_f32_ops, U32f, R32i, float, 8)
DEFINE_FLOAT_OPS(va_d32_ops, U32d, R32l, double, 4)
DEFINE_FLOAT_OPS(va_f64_ops, U64f, R64i, float, 16)
DEFINE_FLOAT_OPS(va_d64_ops, U64d, R64l, double, 8)
DEFINE_FLOAT_NEG(va_f4_neg, U4f, float, 1)
DEFINE_FLOAT_NEG(va_f8_neg, U8f, float, 2)
DEFINE_FLOAT_NEG(va_d8_neg, U8d, double, 1)
DEFINE_FLOAT_NEG(va_f16_neg, U16f, float, 4)
DEFINE_FLOAT_NEG(va_d16_neg, U16d, double, 2)
DEFINE_FLOAT_CMP(va_f8_cmp, V8f, R8i, float, 2)
DEFINE_FLOAT_CMP(va_d8_cmp, V8d, R8l, double, 1)
DEFINE_FLOAT_CMP(va_f16_cmp, V16f, R16i, float, 4)
DEFINE_FLOAT_CMP(va_d16_cmp, V16d, R16l, double, 2)


void va_ucmp_compose(const unsigned* a, const unsigned* b, unsigned* o)
{
    U16u ua, ub;
    U16i ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = (ua.v < ub.v) / 2;
    for (int i = 0; i < 4; i++)
    {
        o[i] = (unsigned)ur.e[i];
    }
}

void va_ucmp_shift(const unsigned* a, const unsigned* b, unsigned* o)
{
    U16u ua, ub;
    U16i ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = (ua.v < ub.v) >> 1;
    for (int i = 0; i < 4; i++)
    {
        o[i] = (unsigned)ur.e[i];
    }
}

int va_cmp_type_check(const unsigned* ua_p, const unsigned* ub_p, const float* fa_p, const float* fb_p)
{
    U16u ua, ub;
    U16f fa, fb;
    U16i ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = ua_p[i];
        ub.e[i] = ub_p[i];
        fa.e[i] = fa_p[i];
        fb.e[i] = fb_p[i];
    }
    ur.v = (ua.v < ub.v);
    int r = _Generic((ua.v < ub.v), V16i: 1, default: 0);
    r += _Generic((fa.v < fb.v), V16i: 2, default: 0);
    r += sizeof(ua.v < ub.v) == 16 ? 4 : 0;
    r += sizeof(fa.v < fb.v) == 16 ? 8 : 0;
    r += ur.e[0] == -1 && ur.e[1] == 0 ? 16 : 0;
    return r;
}
