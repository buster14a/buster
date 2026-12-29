// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Integer scalar and supported integer vector overloads of __builtin_elementwise_min and __builtin_elementwise_max,
// plus the four <emmintrin.h> SSE2 entry points backed by them (#6854).
#include <emmintrin.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#if !defined(__clang__)
#if !defined(__has_builtin) || __has_builtin(__builtin_elementwise_min) || __has_builtin(__builtin_elementwise_max)
#error "partial generic elementwise min/max should not advertise full __has_builtin support"
#endif
#endif

typedef short EwAlignedShort __attribute__((aligned(8)));
typedef char EwV1C __attribute__((vector_size(1)));
typedef unsigned char EwV1UC __attribute__((vector_size(1)));
typedef unsigned char EwV2UC __attribute__((vector_size(2)));
typedef short EwV1S __attribute__((vector_size(2)));
typedef signed char EwV4SC __attribute__((vector_size(4)));
typedef short EwV2S __attribute__((vector_size(4)));
typedef unsigned char EwV8UC __attribute__((vector_size(8)));
typedef short EwV4S __attribute__((vector_size(8)));
typedef int EwV2I __attribute__((vector_size(8)));
typedef unsigned int EwV2U __attribute__((vector_size(8)));
typedef long EwV1L __attribute__((vector_size(8)));
typedef unsigned long EwV1UL __attribute__((vector_size(8)));
typedef char EwV16C __attribute__((vector_size(16)));
typedef signed char EwV16SC __attribute__((vector_size(16)));
typedef unsigned char EwV16UC __attribute__((vector_size(16)));
typedef short EwV8S __attribute__((vector_size(16)));
typedef unsigned short EwV8US __attribute__((vector_size(16)));
typedef int EwV4I __attribute__((vector_size(16)));
typedef unsigned int EwV4U __attribute__((vector_size(16)));
typedef long EwV2L __attribute__((vector_size(16)));
typedef unsigned long EwV2UL __attribute__((vector_size(16)));
typedef long long EwV2LL __attribute__((vector_size(16)));
typedef long long EwV2LLU __attribute__((vector_size(16), aligned(1)));
typedef __int128 EwV1I128 __attribute__((vector_size(16)));
typedef unsigned __int128 EwV1U128 __attribute__((vector_size(16)));
typedef unsigned char EwV32UC __attribute__((vector_size(32)));
typedef short EwV16S __attribute__((vector_size(32)));
typedef long EwV4L __attribute__((vector_size(32)));
typedef __int128 EwV2I128 __attribute__((vector_size(32)));
typedef unsigned __int128 EwV2U128 __attribute__((vector_size(32)));
typedef unsigned char EwV64UC __attribute__((vector_size(64)));
typedef unsigned long EwV8UL __attribute__((vector_size(64)));
typedef __int128 EwV4I128 __attribute__((vector_size(64)));
typedef unsigned __int128 EwV4U128 __attribute__((vector_size(64)));

enum EwEnum
{
    EW_NEG = -7,
    EW_POS = 11,
};

struct EwBits
{
    short s5 : 5;
    unsigned u5 : 5;
    signed char sc4 : 4;
    unsigned char uc4 : 4;
    long l35 : 35;
    unsigned long ul35 : 35;
};

#define EW_TYPE_ID(x) _Generic((x), \
    char: 1, \
    signed char: 2, \
    unsigned char: 3, \
    short: 4, \
    unsigned short: 5, \
    int: 6, \
    unsigned int: 7, \
    long: 8, \
    unsigned long: 9, \
    long long: 10, \
    unsigned long long: 11, \
    __int128: 12, \
    unsigned __int128: 13, \
    default: 0)

#define EW_I128_PAIR(hi, lo) ((__int128)(((unsigned __int128)(uint64_t)(hi) << 64) | (unsigned __int128)(uint64_t)(lo)))
#define EW_U128_PAIR(hi, lo) (((unsigned __int128)(uint64_t)(hi) << 64) | (unsigned __int128)(uint64_t)(lo))

// Exact result types with no implicit promotions.
_Static_assert(EW_TYPE_ID(__builtin_elementwise_min((char)1, (char)2)) == 1, "char");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_max((signed char)1, (signed char)2)) == 2, "signed char");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_min((unsigned char)1, (unsigned char)2)) == 3, "unsigned char");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_max((short)1, (short)2)) == 4, "short");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_min((unsigned short)1, (unsigned short)2)) == 5, "unsigned short");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_max(1, 2)) == 6, "int");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_min(1u, 2u)) == 7, "unsigned");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_max(1l, 2l)) == 8, "long");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_min(1ul, 2ul)) == 9, "unsigned long");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_max(1ll, 2ll)) == 10, "long long");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_min(1ull, 2ull)) == 11, "unsigned long long");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_max((__int128)1, (__int128)2)) == 12, "i128");
_Static_assert(EW_TYPE_ID(__builtin_elementwise_min((unsigned __int128)1, (unsigned __int128)2)) == 13, "u128");

_Static_assert(sizeof(__builtin_elementwise_min((char)1, (char)2)) == 1, "sz char");
_Static_assert(sizeof(__builtin_elementwise_min((short)1, (short)2)) == 2, "sz short");
_Static_assert(_Generic(__builtin_elementwise_min((EwV16C){ 0 }, (EwV16C){ 0 }), EwV16C: 1, EwV16SC: 2, default: 0) == 1, "v16c");
_Static_assert(_Generic(__builtin_elementwise_min((EwV16SC){ 0 }, (EwV16SC){ 0 }), EwV16C: 1, EwV16SC: 2, default: 0) == 2, "v16sc");
_Static_assert(_Generic(__builtin_elementwise_min((EwV8S){ 0 }, (EwV8S){ 0 }), EwV8S: 1, EwV8US: 2, default: 0) == 1, "v8s");
_Static_assert(_Generic(__builtin_elementwise_min((EwV8US){ 0 }, (EwV8US){ 0 }), EwV8S: 1, EwV8US: 2, default: 0) == 2, "v8us");
_Static_assert(_Generic(__builtin_elementwise_min((EwV2L){ 0 }, (EwV2L){ 0 }), EwV2L: 1, EwV2LL: 2, default: 0) == 1, "v2l");
_Static_assert(_Generic(__builtin_elementwise_min((EwV2LL){ 0 }, (EwV2LL){ 0 }), EwV2L: 1, EwV2LL: 2, default: 0) == 2, "v2ll");
_Static_assert(_Generic(__builtin_elementwise_min((EwV1I128){ 0 }, (EwV1I128){ 0 }), EwV1I128: 1, EwV1U128: 2, default: 0) == 1, "v1i128");
_Static_assert(sizeof(__builtin_elementwise_min((EwV2LL){ 1, 2 }, (EwV2LLU){ 3, 0 })) == 16, "aligned vec typedef");

// Integer constant expressions, enums, bit-field width, array dimension, null pointer constant and __builtin_constant_p.
_Static_assert(__builtin_elementwise_min((char)-5, (char)3) == -5, "ice char");
_Static_assert(__builtin_elementwise_max((unsigned char)250, (unsigned char)10) == 250, "ice uchar");
_Static_assert(__builtin_elementwise_min((short)-32768, (short)32767) == -32768, "ice short");
_Static_assert(__builtin_elementwise_max(1u, 0xffffffffu) == 0xffffffffu, "ice uint");
_Static_assert(__builtin_elementwise_min(LONG_MIN, LONG_MAX) == LONG_MIN, "ice long");
_Static_assert(__builtin_elementwise_min(EW_I128_PAIR(0x8000000000000000ULL, 0ULL), EW_I128_PAIR(0x7fffffffffffffffULL, 0xffffffffffffffffULL)) ==
               EW_I128_PAIR(0x8000000000000000ULL, 0ULL), "ice i128");
_Static_assert(__builtin_elementwise_max(EW_U128_PAIR(0ULL, 0ULL), EW_U128_PAIR(0xffffffffffffffffULL, 0xffffffffffffffffULL)) ==
               EW_U128_PAIR(0xffffffffffffffffULL, 0xffffffffffffffffULL), "ice u128");

enum
{
    EW_CE_MIN = __builtin_elementwise_min(7, 3),
    EW_CE_MAX = __builtin_elementwise_max(7, 3),
};
_Static_assert(EW_CE_MIN == 3 && EW_CE_MAX == 7, "enum");

struct EwBfDim
{
    unsigned bits : __builtin_elementwise_max(2, 5);
};
_Static_assert(sizeof(struct EwBfDim) == sizeof(unsigned), "bf dim");

int ew_arr[__builtin_elementwise_max(2, 6)];
_Static_assert(sizeof(ew_arr) == 6 * sizeof(int), "arr dim");

_Static_assert(__builtin_constant_p(__builtin_elementwise_min(3, 5)) == 1, "cp int");
_Static_assert(__builtin_constant_p(__builtin_elementwise_max((short)-3, (short)5)) == 1, "cp short");
_Static_assert(__builtin_constant_p(__builtin_elementwise_min((__int128)3, (__int128)5)) == 1, "cp i128");
_Static_assert(__builtin_constant_p(__builtin_elementwise_min((EwV8S){ 1 }, (EwV8S){ 2 })) == 0, "cp vec");

void* ew_null_p = __builtin_elementwise_min(0, 1);
short ew_const_s = __builtin_elementwise_min((short)-300, (short)200);
unsigned char ew_const_uc = __builtin_elementwise_max((unsigned char)250, (unsigned char)12);
__int128 ew_const_i128 = __builtin_elementwise_min((__int128)-5, EW_I128_PAIR(0x8000000000000000ULL, 5ULL));
unsigned __int128 ew_const_u128 = __builtin_elementwise_max(EW_U128_PAIR(0x8000000000000000ULL, 5ULL), (unsigned __int128)5);

EwV8S ew_const_v8s = __builtin_elementwise_min(
    (EwV8S){ -32768, 32767, -1, 0, 5, -5, 100, -100 },
    (EwV8S){ 32767, -32768, 0, -1, -5, 5, 100, -101 });
EwV16UC ew_const_v16uc = __builtin_elementwise_max(
    (EwV16UC){ 0, 255, 127, 128, 1, 254, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100 },
    (EwV16UC){ 255, 0, 128, 127, 254, 1, 20, 10, 40, 30, 60, 50, 80, 70, 100, 90 });
EwV1I128 ew_const_v1i128 = __builtin_elementwise_min(
    (EwV1I128){ EW_I128_PAIR(0x8000000000000000ULL, 0ULL) },
    (EwV1I128){ EW_I128_PAIR(0x7fffffffffffffffULL, 0xffffffffffffffffULL) });
EwV8S ew_const_nested = __builtin_elementwise_min(
    __builtin_elementwise_max((EwV8S){ -10, 0, 10, 20, 30, 40, 50, 60 }, (EwV8S){ 0, 0, 0, 0, 0, 0, 0, 0 }),
    (EwV8S){ 25, 25, 25, 25, 25, 25, 25, 25 });

static int ew_cnt_a;
static int ew_cnt_b;
static short ew_next_s_a(short v) { ew_cnt_a += 1; return v; }
static short ew_next_s_b(short v) { ew_cnt_b += 1; return v; }
static __int128 ew_next_128_a(__int128 v) { ew_cnt_a += 1; return v; }
static __int128 ew_next_128_b(__int128 v) { ew_cnt_b += 1; return v; }
static EwV8S ew_next_v8s_a(EwV8S v) { ew_cnt_a += 1; return v; }
static EwV8S ew_next_v8s_b(EwV8S v) { ew_cnt_b += 1; return v; }
static EwV16S ew_next_v16s_a(EwV16S v) { ew_cnt_a += 1; return v; }
static EwV16S ew_next_v16s_b(EwV16S v) { ew_cnt_b += 1; return v; }

void ew_run_emmintrin(int16_t out_min16[8], int16_t out_max16[8], uint8_t out_min8[16], uint8_t out_max8[16])
{
    volatile int seed = 5;
    int s = seed;
    _Alignas(16) int16_t a16[8] = { -32768, 32767, -1, 0, (int16_t)s, (int16_t)-s, 12345, -12345 };
    _Alignas(16) int16_t b16[8] = { 32767, -32768, 0, -1, (int16_t)s, (int16_t)(-s - 1), -12345, 12345 };
    __m128i va16 = _mm_loadu_si128((const __m128i*)a16);
    __m128i vb16 = _mm_loadu_si128((const __m128i*)b16);
    _mm_storeu_si128((__m128i*)out_min16, _mm_min_epi16(va16, vb16));
    _mm_storeu_si128((__m128i*)out_max16, _mm_max_epi16(va16, vb16));

    _Alignas(16) uint8_t a8[16] = { 0, 255, 127, 128, 1, 254, 0, 255, (uint8_t)s, (uint8_t)(s + 120), 64, 192, 128, 127, 42, 42 };
    _Alignas(16) uint8_t b8[16] = { 255, 0, 128, 127, 254, 1, 0, 255, (uint8_t)(s + 1), (uint8_t)(s + 119), 192, 64, 128, 127, 42, 43 };
    __m128i va8 = _mm_loadu_si128((const __m128i*)a8);
    __m128i vb8 = _mm_loadu_si128((const __m128i*)b8);
    _mm_storeu_si128((__m128i*)out_min8, _mm_min_epu8(va8, vb8));
    _mm_storeu_si128((__m128i*)out_max8, _mm_max_epu8(va8, vb8));
}

void ew_run_scalars(int64_t out[32], uint64_t out128[28])
{
    volatile char vc = -10, vc2 = 10;
    volatile signed char vsc = -128, vsc2 = 127;
    volatile unsigned char vuc = 250, vuc2 = 12;
    volatile short vs = -32768, vs2 = 32767;
    volatile unsigned short vus = 65535, vus2 = 100;
    volatile int vi = INT_MIN, vi2 = INT_MAX;
    volatile unsigned int vu = UINT_MAX, vu2 = 0u;
    volatile long vl = LONG_MIN, vl2 = LONG_MAX;
    volatile unsigned long vul = ULONG_MAX, vul2 = 42ul;
    volatile long long vll = LLONG_MIN, vll2 = LLONG_MAX;
    volatile unsigned long long vull = ULLONG_MAX, vull2 = 99ull;
    const short cs = -5;
    _Atomic short atoms = 7;
    EwAlignedShort aligned_s = -3;
    short plain_s = 4;

    struct EwBits bf = { .s5 = -3, .u5 = 29, .sc4 = -6, .uc4 = 13, .l35 = -(1L << 33), .ul35 = (1UL << 34) + 7UL };
    struct EwBits bf2 = { .s5 = -5, .u5 = 4, .sc4 = 5, .uc4 = 2, .l35 = (1L << 33) - 1L, .ul35 = 9UL };

    _Static_assert(_Alignof(__builtin_elementwise_min(aligned_s, plain_s)) == 8, "aligned first");
    _Static_assert(_Alignof(__builtin_elementwise_min(plain_s, aligned_s)) == _Alignof(short), "plain first");
    _Static_assert(EW_TYPE_ID(__builtin_elementwise_min(cs, atoms)) == 4, "const/atomic short");
    _Static_assert(EW_TYPE_ID(__builtin_elementwise_min(bf.s5, plain_s)) == 4, "bf short");
    _Static_assert(EW_TYPE_ID(__builtin_elementwise_min(bf.u5, 10u)) == 7, "bf uint");
    _Static_assert(EW_TYPE_ID(__builtin_elementwise_min(EW_NEG, 0)) == 6, "enumerator int");

    int k = 0;
    out[k++] = __builtin_elementwise_min(vc, vc2);
    out[k++] = __builtin_elementwise_max(vc, vc2);
    out[k++] = __builtin_elementwise_min(vsc, vsc2);
    out[k++] = __builtin_elementwise_max(vsc, vsc2);
    out[k++] = __builtin_elementwise_min(vuc, vuc2);
    out[k++] = __builtin_elementwise_max(vuc, vuc2);
    out[k++] = __builtin_elementwise_min(vs, vs2);
    out[k++] = __builtin_elementwise_max(vs, vs2);
    out[k++] = __builtin_elementwise_min(vus, vus2);
    out[k++] = __builtin_elementwise_max(vus, vus2);
    out[k++] = __builtin_elementwise_min(vi, vi2);
    out[k++] = __builtin_elementwise_max(vi, vi2);
    out[k++] = (int64_t)__builtin_elementwise_min(vu, vu2);
    out[k++] = (int64_t)__builtin_elementwise_max(vu, vu2);
    out[k++] = __builtin_elementwise_min(vl, vl2);
    out[k++] = __builtin_elementwise_max(vl, vl2);
    out[k++] = (int64_t)__builtin_elementwise_min(vul, vul2);
    out[k++] = (int64_t)__builtin_elementwise_max(vul, vul2);
    out[k++] = __builtin_elementwise_min(vll, vll2);
    out[k++] = __builtin_elementwise_max(vll, vll2);
    out[k++] = (int64_t)__builtin_elementwise_min(vull, vull2);
    out[k++] = (int64_t)__builtin_elementwise_max(vull, vull2);
    out[k++] = __builtin_elementwise_min(cs, atoms);
    out[k++] = __builtin_elementwise_max(aligned_s, plain_s);
    out[k++] = __builtin_elementwise_min(bf.s5, bf2.s5);
    out[k++] = __builtin_elementwise_max(bf.s5, plain_s);
    out[k++] = (int64_t)__builtin_elementwise_min(bf.u5, bf2.u5);
    out[k++] = __builtin_elementwise_min(bf.sc4, bf2.sc4);
    out[k++] = __builtin_elementwise_max(bf.uc4, bf2.uc4);
    out[k++] = __builtin_elementwise_min(bf.l35, bf2.l35);
    out[k++] = (int64_t)__builtin_elementwise_max(bf.ul35, bf2.ul35);
    out[k++] = __builtin_elementwise_min(EW_NEG, 0) + __builtin_elementwise_max(EW_NEG, EW_POS);

    volatile __int128 sa[4] = {
        EW_I128_PAIR(0x8000000000000000ULL, 0ULL),
        EW_I128_PAIR(0x8000000000000000ULL, 0ULL),
        EW_I128_PAIR(0x7fffffffffffffffULL, 0ULL),
        EW_I128_PAIR(0xffffffffffffffffULL, 0ULL),
    };
    volatile __int128 sb[4] = {
        EW_I128_PAIR(0x7fffffffffffffffULL, 0xffffffffffffffffULL),
        EW_I128_PAIR(0x8000000000000000ULL, 1ULL),
        EW_I128_PAIR(0x8000000000000000ULL, 1ULL),
        EW_I128_PAIR(0x7fffffffffffffffULL, 1ULL),
    };
    int m = 0;
    for (int i = 0; i < 4; i += 1)
    {
        __int128 a = sa[i], b = sb[i];
        unsigned __int128 lo = (unsigned __int128)__builtin_elementwise_min(a, b);
        unsigned __int128 hi = (unsigned __int128)__builtin_elementwise_max(a, b);
        out128[m++] = (uint64_t)(lo >> 64);
        out128[m++] = (uint64_t)lo;
        out128[m++] = (uint64_t)(hi >> 64);
        out128[m++] = (uint64_t)hi;
    }

    volatile unsigned __int128 ua[3] = {
        EW_U128_PAIR(0ULL, 0ULL),
        EW_U128_PAIR(1ULL, 0ULL),
        EW_U128_PAIR(5ULL, 100ULL),
    };
    volatile unsigned __int128 ub[3] = {
        EW_U128_PAIR(0xffffffffffffffffULL, 0xffffffffffffffffULL),
        EW_U128_PAIR(0ULL, 0xffffffffffffffffULL),
        EW_U128_PAIR(5ULL, 99ULL),
    };
    for (int i = 0; i < 3; i += 1)
    {
        unsigned __int128 a = ua[i], b = ub[i];
        unsigned __int128 lo = __builtin_elementwise_min(a, b);
        unsigned __int128 hi = __builtin_elementwise_max(a, b);
        out128[m++] = (uint64_t)(lo >> 64);
        out128[m++] = (uint64_t)lo;
        out128[m++] = (uint64_t)(hi >> 64);
        out128[m++] = (uint64_t)hi;
    }
}

static size_t ew_put(uint8_t* dst, size_t at, const void* src, size_t n)
{
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0u; i < n; i += 1u)
    {
        dst[at + i] = s[i];
    }
    return at + n;
}

#define EW_VEC_CASE(T, a_init, b_init)                                \
    do                                                                \
    {                                                                 \
        volatile T va_ = a_init;                                      \
        volatile T vb_ = b_init;                                      \
        T a_ = va_;                                                   \
        T b_ = vb_;                                                   \
        T lo_ = __builtin_elementwise_min(a_, b_);                    \
        T hi_ = __builtin_elementwise_max(a_, b_);                    \
        at = ew_put(out, at, &lo_, sizeof(lo_));                      \
        at = ew_put(out, at, &hi_, sizeof(hi_));                      \
    } while (0)

size_t ew_run_vectors(uint8_t* out)
{
    size_t at = 0u;
    EW_VEC_CASE(EwV1C, ((EwV1C){ -10 }), ((EwV1C){ 5 }));
    EW_VEC_CASE(EwV1UC, ((EwV1UC){ 250 }), ((EwV1UC){ 5 }));
    EW_VEC_CASE(EwV2UC, ((EwV2UC){ 0, 255 }), ((EwV2UC){ 128, 127 }));
    EW_VEC_CASE(EwV1S, ((EwV1S){ -32768 }), ((EwV1S){ 32767 }));
    EW_VEC_CASE(EwV4SC, ((EwV4SC){ -128, 127, -1, 0 }), ((EwV4SC){ 127, -128, 0, -1 }));
    EW_VEC_CASE(EwV2S, ((EwV2S){ -32768, 100 }), ((EwV2S){ 32767, -100 }));
    EW_VEC_CASE(EwV8UC, ((EwV8UC){ 0, 1, 127, 128, 254, 255, 42, 99 }), ((EwV8UC){ 255, 254, 128, 127, 1, 0, 42, 98 }));
    EW_VEC_CASE(EwV4S, ((EwV4S){ -32768, 32767, -1, 0 }), ((EwV4S){ 32767, -32768, 0, -1 }));
    EW_VEC_CASE(EwV2I, ((EwV2I){ INT_MIN, INT_MAX }), ((EwV2I){ INT_MAX, INT_MIN }));
    EW_VEC_CASE(EwV2U, ((EwV2U){ 0u, UINT_MAX }), ((EwV2U){ 0x80000000u, 0x7fffffffu }));
    EW_VEC_CASE(EwV1L, ((EwV1L){ LONG_MIN }), ((EwV1L){ LONG_MAX }));
    EW_VEC_CASE(EwV1UL, ((EwV1UL){ ULONG_MAX }), ((EwV1UL){ 0x8000000000000000ul }));
    EW_VEC_CASE(EwV16SC,
                ((EwV16SC){ -128, 127, -1, 0, 1, -2, 64, -64, 127, -128, 0, 0, -1, -1, 126, -127 }),
                ((EwV16SC){ 127, -128, 0, -1, -1, 2, -64, 64, 127, -128, 1, -1, -2, 0, 127, -128 }));
    EW_VEC_CASE(EwV16UC,
                ((EwV16UC){ 0, 255, 127, 128, 1, 254, 0, 255, 10, 200, 128, 127, 64, 192, 42, 42 }),
                ((EwV16UC){ 255, 0, 128, 127, 254, 1, 0, 255, 200, 10, 128, 127, 192, 64, 41, 43 }));
    EW_VEC_CASE(EwV8S,
                ((EwV8S){ -32768, 32767, -1, 0, 1000, -1000, 32767, -32768 }),
                ((EwV8S){ 32767, -32768, 0, -1, -1000, 1000, 32767, -32768 }));
    EW_VEC_CASE(EwV8US,
                ((EwV8US){ 0, 65535, 32767, 32768, 1, 65534, 100, 100 }),
                ((EwV8US){ 65535, 0, 32768, 32767, 65534, 1, 99, 101 }));
    EW_VEC_CASE(EwV4I, ((EwV4I){ INT_MIN, INT_MAX, -1, 0 }), ((EwV4I){ INT_MAX, INT_MIN, 0, -1 }));
    EW_VEC_CASE(EwV4U, ((EwV4U){ 0u, UINT_MAX, 0x7fffffffu, 0x80000000u }), ((EwV4U){ UINT_MAX, 0u, 0x80000000u, 0x7fffffffu }));
    EW_VEC_CASE(EwV2L,
                ((EwV2L){ LONG_MIN, (long)0xffffffff80000000UL }),
                ((EwV2L){ LONG_MAX, (long)0xffffffff7fffffffUL }));
    EW_VEC_CASE(EwV2UL,
                ((EwV2UL){ 0ul, 0x80000000fffffffful }),
                ((EwV2UL){ ULONG_MAX, 0x8000000000000000ul }));
    EW_VEC_CASE(EwV1I128,
                ((EwV1I128){ EW_I128_PAIR(0x8000000000000000ULL, 0ULL) }),
                ((EwV1I128){ EW_I128_PAIR(0x7fffffffffffffffULL, 0xffffffffffffffffULL) }));
    EW_VEC_CASE(EwV1U128,
                ((EwV1U128){ EW_U128_PAIR(0xffffffffffffffffULL, 0xffffffffffffffffULL) }),
                ((EwV1U128){ EW_U128_PAIR(0x8000000000000000ULL, 0ULL) }));
    EW_VEC_CASE(EwV32UC,
                ((EwV32UC){ 0, 255, 1, 254, 127, 128, 50, 60, 70, 80, 90, 100, 110, 120, 130, 140,
                            150, 160, 170, 180, 190, 200, 210, 220, 230, 240, 250, 5, 15, 25, 35, 45 }),
                ((EwV32UC){ 255, 0, 254, 1, 128, 127, 60, 50, 80, 70, 100, 90, 120, 110, 140, 130,
                            160, 150, 180, 170, 200, 190, 220, 210, 240, 230, 5, 250, 25, 15, 45, 35 }));
    EW_VEC_CASE(EwV4L,
                ((EwV4L){ LONG_MIN, LONG_MAX, -1L, (long)0x0000000700000005UL }),
                ((EwV4L){ LONG_MAX, LONG_MIN, 0L, (long)0x0000000700000004UL }));
    EW_VEC_CASE(EwV2I128,
                ((EwV2I128){ EW_I128_PAIR(0x8000000000000000ULL, 0ULL), EW_I128_PAIR(0x8000000000000000ULL, 0ULL) }),
                ((EwV2I128){ EW_I128_PAIR(0x7fffffffffffffffULL, 0xffffffffffffffffULL), EW_I128_PAIR(0x8000000000000000ULL, 1ULL) }));
    EW_VEC_CASE(EwV2U128,
                ((EwV2U128){ EW_U128_PAIR(0ULL, 0ULL), EW_U128_PAIR(1ULL, 0ULL) }),
                ((EwV2U128){ EW_U128_PAIR(0xffffffffffffffffULL, 0xffffffffffffffffULL), EW_U128_PAIR(0ULL, 0xffffffffffffffffULL) }));
    EW_VEC_CASE(EwV64UC,
                ((EwV64UC){ 0, 255, 127, 128, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120,
                            130, 140, 150, 160, 170, 180, 190, 200, 210, 220, 230, 240, 250, 5, 15, 25,
                            35, 45, 55, 65, 75, 85, 95, 105, 115, 125, 135, 145, 155, 165, 175, 185,
                            195, 205, 215, 225, 235, 245, 255, 0, 1, 2, 3, 4, 5, 6, 7, 8 }),
                ((EwV64UC){ 255, 0, 128, 127, 20, 10, 40, 30, 60, 50, 80, 70, 100, 90, 120, 110,
                            140, 130, 160, 150, 180, 170, 200, 190, 220, 210, 240, 230, 5, 250, 25, 15,
                            45, 35, 65, 55, 85, 75, 105, 95, 125, 115, 145, 135, 165, 155, 185, 175,
                            205, 195, 225, 215, 245, 235, 0, 255, 8, 7, 6, 5, 4, 3, 2, 1 }));
    EW_VEC_CASE(EwV8UL,
                ((EwV8UL){ 0ul, ULONG_MAX, 1ul, 2ul, 0x8000000000000000ul, 0x7ffffffffffffffful, 0x0000000300000001ul, 0x0000000300000002ul }),
                ((EwV8UL){ ULONG_MAX, 0ul, 2ul, 1ul, 0x7ffffffffffffffful, 0x8000000000000000ul, 0x0000000300000002ul, 0x0000000300000001ul }));
    EW_VEC_CASE(EwV4I128,
                ((EwV4I128){ EW_I128_PAIR(0x8000000000000000ULL, 0ULL), EW_I128_PAIR(0x7fffffffffffffffULL, 0xffffffffffffffffULL), -1, 0 }),
                ((EwV4I128){ EW_I128_PAIR(0x7fffffffffffffffULL, 0xffffffffffffffffULL), EW_I128_PAIR(0x8000000000000000ULL, 0ULL), 0, -1 }));
    EW_VEC_CASE(EwV4U128,
                ((EwV4U128){ 0u, EW_U128_PAIR(0xffffffffffffffffULL, 0xffffffffffffffffULL), 1u, EW_U128_PAIR(0x8000000000000000ULL, 0ULL) }),
                ((EwV4U128){ EW_U128_PAIR(0xffffffffffffffffULL, 0xffffffffffffffffULL), 0u, 2u, EW_U128_PAIR(0x7fffffffffffffffULL, 0xffffffffffffffffULL) }));

    volatile EwV2LL al1 = { -10, 20 };
    volatile EwV2LLU al2 = { 10, -20 };
    EwV2LL al_lo = __builtin_elementwise_min(al1, al2);
    EwV2LL al_hi = __builtin_elementwise_max(al1, al2);
    at = ew_put(out, at, &al_lo, sizeof(al_lo));
    at = ew_put(out, at, &al_hi, sizeof(al_hi));
    return at;
}

void ew_run_eval_and_switch(int out[8])
{
    ew_cnt_a = 0;
    ew_cnt_b = 0;
    short rs = __builtin_elementwise_min(ew_next_s_a(-3), ew_next_s_b(4));
    __int128 r128 = __builtin_elementwise_max(ew_next_128_a((__int128)-5), ew_next_128_b((__int128)7));
    EwV8S r8 = __builtin_elementwise_max(
        ew_next_v8s_a((EwV8S){ 1, -2, 3, -4, 5, -6, 7, -8 }),
        ew_next_v8s_b((EwV8S){ -1, 2, -3, 4, -5, 6, -7, 8 }));
    EwV16S r16 = __builtin_elementwise_min(
        ew_next_v16s_a((EwV16S){ 1, 2, 3, 4, 5, 6, 7, 8, -1, -2, -3, -4, -5, -6, -7, -8 }),
        ew_next_v16s_b((EwV16S){ 8, 7, 6, 5, 4, 3, 2, 1, -8, -7, -6, -5, -4, -3, -2, -1 }));

    volatile int sw = 3;
    int hit = 0;
    switch (sw)
    {
        case __builtin_elementwise_min(3, 9): hit = 11; break;
        case __builtin_elementwise_max(3, 9): hit = 22; break;
        default: hit = 33; break;
    }
    volatile int p1 = 100, p2 = 200, p3 = 300, p4 = 400;
    int expr = (p1 + p2) + __builtin_elementwise_min(p3, p4) + (p2 - p1) + __builtin_elementwise_max(p1, p3);

    out[0] = ew_cnt_a;
    out[1] = ew_cnt_b;
    out[2] = (int)rs + (int)r128;
    out[3] = (int)r8[0] + (int)r8[1] + (int)r16[0] + (int)r16[15];
    out[4] = hit;
    out[5] = __builtin_constant_p(__builtin_elementwise_min(p1, 2));
    out[6] = expr;
    out[7] = ew_null_p == NULL;
}
