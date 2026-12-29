// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SSE2 128-bit vector-count packed shifts: __builtin_ia32_{psllw128,psrlw128,psraw128,
// pslld128,psrld128,psrad128,psllq128,psrlq128} and public <emmintrin.h> wrappers
// (_mm_{sll,srl,sra}_epi16, _mm_{sll,srl,sra}_epi32, _mm_{sll,srl}_epi64). Covers
// __has_builtin queries (incl. non-SSE2 psraq128 and AVX2/AVX-512 per-lane shifts
// reporting 0), exact return/lane types, 16-byte vector operand conversions, unsigned
// 64-bit low-half count semantics (incl. 0x10001 and 0x100000001), ignored high half,
// out-of-range zero vs sign-fill saturation, constant-vector runtime lowering, single
// evaluation, static constant vector initializers (Clang-compatible; GCC rejects),
// register pressure, and SysV vector ABI (#6847).
#include "sse_count_v.h"
#include <limits.h>

#if !defined(__SSE__) || !__SSE__ || !defined(__SSE2__) || !__SSE2__
#error "baseline x86-64 must report __SSE__ and __SSE2__"
#endif
#if !defined(__has_builtin)
#error "__has_builtin must be defined"
#endif
#if !__has_builtin(__builtin_ia32_psllw128) || !__has_builtin(__builtin_ia32_psrlw128) || !__has_builtin(__builtin_ia32_psraw128) || \
    !__has_builtin(__builtin_ia32_pslld128) || !__has_builtin(__builtin_ia32_psrld128) || !__has_builtin(__builtin_ia32_psrad128) || \
    !__has_builtin(__builtin_ia32_psllq128) || !__has_builtin(__builtin_ia32_psrlq128)
#error "all eight SSE2 128-bit vector-count shift builtins must report 1 from __has_builtin"
#endif
#if __has_builtin(__builtin_ia32_psllw1280) || __has_builtin(__builtin_ia32_psrlw128_extra) || __has_builtin(__builtin_ia32_psraw128x) || \
    __has_builtin(__builtin_ia32_pslld1280) || __has_builtin(__builtin_ia32_psrld128_extra) || __has_builtin(__builtin_ia32_psrad128x) || \
    __has_builtin(__builtin_ia32_psllq1280) || __has_builtin(__builtin_ia32_psrlq128_extra) || __has_builtin(__builtin_ia32_psraq128)
#error "prefix matches and non-SSE2 psraq128 must report 0 from __has_builtin"
#endif
#if __has_builtin(__builtin_ia32_psllv4si) || __has_builtin(__builtin_ia32_psrlv4si) || __has_builtin(__builtin_ia32_psrav4si) || \
    __has_builtin(__builtin_ia32_psllv2di) || __has_builtin(__builtin_ia32_psrlv2di) || __has_builtin(__builtin_ia32_psrav2di) || \
    __has_builtin(__builtin_ia32_psllv8hi) || __has_builtin(__builtin_ia32_psrlv8hi) || __has_builtin(__builtin_ia32_psrav8hi)
#error "per-lane AVX2/AVX-512 variable shifts must report 0 from __has_builtin"
#endif

extern ScvV8hi scv_v8hi_sample;
extern ScvV8hu scv_v8hu_sample;
extern ScvV4si scv_v4si_sample;
extern ScvV4su scv_v4su_sample;
extern ScvV2di scv_v2di_sample;
extern ScvV2du scv_v2du_sample;
extern __m128i scv_m128i_sample;
extern ScvV16qi scv_v16qi_sample;
extern ScvV4sf scv_v4sf_sample;
extern ScvV2df scv_v2df_sample;

// Exact return types: direct builtins return __v8hi / __v4si / __v2di; public wrappers return __m128i.
_Static_assert(_Generic(__builtin_ia32_psllw128(scv_v8hi_sample, scv_v8hi_sample), ScvV8hi: 1, ScvV8hu: 0, ScvV4si: 0, ScvV2di: 0, default: 0), "psllw128 type");
_Static_assert(_Generic(__builtin_ia32_psrlw128(scv_v8hi_sample, scv_v8hi_sample), ScvV8hi: 1, ScvV8hu: 0, ScvV4si: 0, ScvV2di: 0, default: 0), "psrlw128 type");
_Static_assert(_Generic(__builtin_ia32_psraw128(scv_v8hi_sample, scv_v8hi_sample), ScvV8hi: 1, ScvV8hu: 0, ScvV4si: 0, ScvV2di: 0, default: 0), "psraw128 type");
_Static_assert(_Generic(__builtin_ia32_pslld128(scv_v4si_sample, scv_v4si_sample), ScvV4si: 1, ScvV4su: 0, ScvV8hi: 0, ScvV2di: 0, default: 0), "pslld128 type");
_Static_assert(_Generic(__builtin_ia32_psrld128(scv_v4si_sample, scv_v4si_sample), ScvV4si: 1, ScvV4su: 0, ScvV8hi: 0, ScvV2di: 0, default: 0), "psrld128 type");
_Static_assert(_Generic(__builtin_ia32_psrad128(scv_v4si_sample, scv_v4si_sample), ScvV4si: 1, ScvV4su: 0, ScvV8hi: 0, ScvV2di: 0, default: 0), "psrad128 type");
_Static_assert(_Generic(__builtin_ia32_psllq128(scv_v2di_sample, scv_v2di_sample), ScvV2di: 1, ScvV2l: 0, ScvV2du: 0, ScvV4si: 0, default: 0), "psllq128 type");
_Static_assert(_Generic(__builtin_ia32_psrlq128(scv_v2di_sample, scv_v2di_sample), ScvV2di: 1, ScvV2l: 0, ScvV2du: 0, ScvV4si: 0, default: 0), "psrlq128 type");

_Static_assert(_Generic(__builtin_ia32_psllw128(scv_v8hi_sample, scv_v8hi_sample)[0], short: 1, unsigned short: 0, int: 0, default: 0), "psllw128 lane");
_Static_assert(_Generic(__builtin_ia32_psrad128(scv_v4si_sample, scv_v4si_sample)[3], int: 1, unsigned int: 0, short: 0, default: 0), "psrad128 lane");
_Static_assert(_Generic(__builtin_ia32_psrlq128(scv_v2di_sample, scv_v2di_sample)[1], long long: 1, long: 0, unsigned long long: 0, default: 0), "psrlq128 lane");

// Cross-type 16-byte vector operand conversions keep the builtin's exact result type.
_Static_assert(_Generic(__builtin_ia32_psllw128(scv_v2di_sample, scv_v4sf_sample), ScvV8hi: 1, ScvV2di: 0, ScvV4sf: 0, default: 0), "psllw128 conv");
_Static_assert(_Generic(__builtin_ia32_psrld128(scv_v16qi_sample, scv_v2df_sample), ScvV4si: 1, ScvV16qi: 0, ScvV2df: 0, default: 0), "psrld128 conv");
_Static_assert(_Generic(__builtin_ia32_psllq128(scv_v8hu_sample, scv_v4su_sample), ScvV2di: 1, ScvV8hu: 0, ScvV4su: 0, default: 0), "psllq128 conv");

_Static_assert(_Generic(_mm_sll_epi16(scv_m128i_sample, scv_m128i_sample), __m128i: 1, ScvV8hi: 0, ScvV2l: 0, default: 0), "_mm_sll_epi16 type");
_Static_assert(_Generic(_mm_srl_epi16(scv_m128i_sample, scv_m128i_sample), __m128i: 1, ScvV8hi: 0, ScvV2l: 0, default: 0), "_mm_srl_epi16 type");
_Static_assert(_Generic(_mm_sra_epi16(scv_m128i_sample, scv_m128i_sample), __m128i: 1, ScvV8hi: 0, ScvV2l: 0, default: 0), "_mm_sra_epi16 type");
_Static_assert(_Generic(_mm_sll_epi32(scv_m128i_sample, scv_m128i_sample), __m128i: 1, ScvV4si: 0, ScvV2l: 0, default: 0), "_mm_sll_epi32 type");
_Static_assert(_Generic(_mm_srl_epi32(scv_m128i_sample, scv_m128i_sample), __m128i: 1, ScvV4si: 0, ScvV2l: 0, default: 0), "_mm_srl_epi32 type");
_Static_assert(_Generic(_mm_sra_epi32(scv_m128i_sample, scv_m128i_sample), __m128i: 1, ScvV4si: 0, ScvV2l: 0, default: 0), "_mm_sra_epi32 type");
_Static_assert(_Generic(_mm_sll_epi64(scv_m128i_sample, scv_m128i_sample), __m128i: 1, ScvV4si: 0, ScvV2l: 0, default: 0), "_mm_sll_epi64 type");
_Static_assert(_Generic(_mm_srl_epi64(scv_m128i_sample, scv_m128i_sample), __m128i: 1, ScvV4si: 0, ScvV2l: 0, default: 0), "_mm_srl_epi64 type");

_Static_assert(sizeof(__builtin_ia32_psllw128(scv_v8hi_sample, scv_v8hi_sample)) == 16u, "psllw128 size");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_psraw128(scv_v8hi_sample, scv_v8hi_sample))) == 16u, "psraw128 align");
_Static_assert(sizeof(__builtin_ia32_pslld128(scv_v4si_sample, scv_v4si_sample)) == 16u, "pslld128 size");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_psrad128(scv_v4si_sample, scv_v4si_sample))) == 16u, "psrad128 align");
_Static_assert(sizeof(__builtin_ia32_psllq128(scv_v2di_sample, scv_v2di_sample)) == 16u, "psllq128 size");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_psrlq128(scv_v2di_sample, scv_v2di_sample))) == 16u, "psrlq128 align");
_Static_assert(sizeof(_mm_sll_epi64(scv_m128i_sample, scv_m128i_sample)) == 16u, "_mm_sll_epi64 size");

#define BUSTER_SCV_KIND(e)                                                                                                      \
    _Generic((e),                                                                                                               \
        ScvV8hi: 1,                                                                                                             \
        ScvV8hu: 2,                                                                                                             \
        ScvV4si: 3,                                                                                                             \
        ScvV4su: 4,                                                                                                             \
        ScvV2di: 5,                                                                                                             \
        ScvV2l: 6,                                                                                                              \
        ScvV2du: 7,                                                                                                             \
        short: 8,                                                                                                               \
        int: 9,                                                                                                                 \
        long long: 10,                                                                                                          \
        default: 99)
#define BUSTER_SCV_TYPED(e) { #e, BUSTER_SCV_KIND(e), sizeof(e), _Alignof(__typeof__(e)) }

const ScvTyped scv_typed[] = {
    BUSTER_SCV_TYPED(__builtin_ia32_psllw128(scv_v8hi_sample, scv_v8hi_sample)),
    BUSTER_SCV_TYPED(__builtin_ia32_psrlw128(scv_v8hi_sample, scv_v2di_sample)),
    BUSTER_SCV_TYPED(__builtin_ia32_psraw128(scv_v4sf_sample, scv_v2df_sample)),
    BUSTER_SCV_TYPED(__builtin_ia32_pslld128(scv_v4si_sample, scv_v4si_sample)),
    BUSTER_SCV_TYPED(__builtin_ia32_psrld128(scv_v16qi_sample, scv_v8hu_sample)),
    BUSTER_SCV_TYPED(__builtin_ia32_psrad128(scv_v2du_sample, scv_v4su_sample)),
    BUSTER_SCV_TYPED(__builtin_ia32_psllq128(scv_v2di_sample, scv_v2di_sample)),
    BUSTER_SCV_TYPED(__builtin_ia32_psrlq128(scv_v8hi_sample, scv_v4sf_sample)),
    BUSTER_SCV_TYPED(__builtin_ia32_psllw128(scv_v8hi_sample, scv_v8hi_sample)[0]),
    BUSTER_SCV_TYPED(__builtin_ia32_pslld128(scv_v4si_sample, scv_v4si_sample)[0]),
    BUSTER_SCV_TYPED(__builtin_ia32_psllq128(scv_v2di_sample, scv_v2di_sample)[0]),
    BUSTER_SCV_TYPED(_mm_sll_epi16(scv_m128i_sample, scv_m128i_sample)),
    BUSTER_SCV_TYPED(_mm_srl_epi16(scv_m128i_sample, scv_m128i_sample)),
    BUSTER_SCV_TYPED(_mm_sra_epi16(scv_m128i_sample, scv_m128i_sample)),
    BUSTER_SCV_TYPED(_mm_sll_epi32(scv_m128i_sample, scv_m128i_sample)),
    BUSTER_SCV_TYPED(_mm_srl_epi32(scv_m128i_sample, scv_m128i_sample)),
    BUSTER_SCV_TYPED(_mm_sra_epi32(scv_m128i_sample, scv_m128i_sample)),
    BUSTER_SCV_TYPED(_mm_sll_epi64(scv_m128i_sample, scv_m128i_sample)),
    BUSTER_SCV_TYPED(_mm_srl_epi64(scv_m128i_sample, scv_m128i_sample)),
    { 0, 0, 0, 0 },
};

// Constant static vector initializers (Clang-compatible folding; GCC rejects as non-constant).
#define BUSTER_SCV_W_BASE ((ScvV8hi){ -2, 1, -32768, 0, 0x7fff, 0x1122, -13, -1 })
#define BUSTER_SCV_D_BASE ((ScvV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff })
#define BUSTER_SCV_Q_BASE ((ScvV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL })

static const ScvV8hi scv_const_base_w = BUSTER_SCV_W_BASE;
static const ScvV2di scv_const_cnt_3 = { 3LL, (long long)0xdeadbeefcafebabeULL };

const ScvV8hi scv_init_sllw_0 = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 0LL, 0LL }));
const ScvV8hi scv_init_sllw_1 = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 1LL, 0LL }));
const ScvV8hi scv_init_sllw_7 = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV8hi){ 7, 0, 0, 0, 0, 0, 0, 0 }));
const ScvV8hi scv_init_sllw_15 = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 15LL, 0LL }));
const ScvV8hi scv_init_sllw_16 = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 16LL, 0LL }));
const ScvV8hi scv_init_sllw_hi_ignored = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 3LL, -1LL }));
const ScvV8hi scv_init_sllw_word1_nz = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV8hi){ 1, 1, 0, 0, 0, 0, 0, 0 }));
const ScvV8hi scv_init_sllw_over32 = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 0x100000001LL, 0LL }));
const ScvV8hi scv_init_sllw_max = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ -1LL, -1LL }));

const ScvV8hi scv_init_srlw_0 = __builtin_ia32_psrlw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 0LL, 0LL }));
const ScvV8hi scv_init_srlw_1 = __builtin_ia32_psrlw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 1LL, 0LL }));
const ScvV8hi scv_init_srlw_15 = __builtin_ia32_psrlw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 15LL, 0LL }));
const ScvV8hi scv_init_srlw_16 = __builtin_ia32_psrlw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 16LL, 0LL }));
const ScvV8hi scv_init_srlw_hi_ignored = __builtin_ia32_psrlw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 4LL, (long long)0x8877665544332211ULL }));
const ScvV8hi scv_init_srlw_over32 = __builtin_ia32_psrlw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 0x100000001LL, 0LL }));

const ScvV8hi scv_init_sraw_0 = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 0LL, 0LL }));
const ScvV8hi scv_init_sraw_1 = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 1LL, 0LL }));
const ScvV8hi scv_init_sraw_15 = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 15LL, 0LL }));
const ScvV8hi scv_init_sraw_16 = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 16LL, 0LL }));
const ScvV8hi scv_init_sraw_hi_ignored = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV8hi){ 5, 0, 0, 0, -1, 0x7fff, -32768, 42 }));
const ScvV8hi scv_init_sraw_word1_nz = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV8hi){ 1, 1, 0, 0, 0, 0, 0, 0 }));
const ScvV8hi scv_init_sraw_over32 = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 0x100000001LL, 0LL }));
const ScvV8hi scv_init_sraw_max = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV2di){ -1LL, 0LL }));

const ScvV4si scv_init_slld_0 = __builtin_ia32_pslld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 0LL, 0LL }));
const ScvV4si scv_init_slld_1 = __builtin_ia32_pslld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 1LL, 0LL }));
const ScvV4si scv_init_slld_31 = __builtin_ia32_pslld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 31LL, 0LL }));
const ScvV4si scv_init_slld_32 = __builtin_ia32_pslld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 32LL, 0LL }));
const ScvV4si scv_init_slld_hi_ignored = __builtin_ia32_pslld128(BUSTER_SCV_D_BASE, ((ScvV4si){ 7, 0, -1, 0x7fffffff }));
const ScvV4si scv_init_slld_over32 = __builtin_ia32_pslld128(BUSTER_SCV_D_BASE, ((ScvV4si){ 1, 1, 0, 0 }));

const ScvV4si scv_init_srld_0 = __builtin_ia32_psrld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 0LL, 0LL }));
const ScvV4si scv_init_srld_1 = __builtin_ia32_psrld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 1LL, 0LL }));
const ScvV4si scv_init_srld_31 = __builtin_ia32_psrld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 31LL, 0LL }));
const ScvV4si scv_init_srld_32 = __builtin_ia32_psrld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 32LL, 0LL }));
const ScvV4si scv_init_srld_over32 = __builtin_ia32_psrld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 0x100000001LL, 0LL }));

const ScvV4si scv_init_srad_0 = __builtin_ia32_psrad128(BUSTER_SCV_D_BASE, ((ScvV2di){ 0LL, 0LL }));
const ScvV4si scv_init_srad_1 = __builtin_ia32_psrad128(BUSTER_SCV_D_BASE, ((ScvV2di){ 1LL, 0LL }));
const ScvV4si scv_init_srad_31 = __builtin_ia32_psrad128(BUSTER_SCV_D_BASE, ((ScvV2di){ 31LL, 0LL }));
const ScvV4si scv_init_srad_32 = __builtin_ia32_psrad128(BUSTER_SCV_D_BASE, ((ScvV2di){ 32LL, 0LL }));
const ScvV4si scv_init_srad_hi_ignored = __builtin_ia32_psrad128(BUSTER_SCV_D_BASE, ((ScvV2di){ 9LL, (long long)0x123456789abcdef0ULL }));
const ScvV4si scv_init_srad_over32 = __builtin_ia32_psrad128(BUSTER_SCV_D_BASE, ((ScvV2di){ 0x100000001LL, 0LL }));
const ScvV4si scv_init_srad_sign64 = __builtin_ia32_psrad128(BUSTER_SCV_D_BASE, ((ScvV2di){ LLONG_MIN, 0LL }));

const ScvV2di scv_init_sllq_0 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 0LL, 0LL }));
const ScvV2di scv_init_sllq_1 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 1LL, 0LL }));
const ScvV2di scv_init_sllq_31 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 31LL, 0LL }));
const ScvV2di scv_init_sllq_32 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 32LL, 0LL }));
const ScvV2di scv_init_sllq_63 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 63LL, 0LL }));
const ScvV2di scv_init_sllq_64 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 64LL, 0LL }));
const ScvV2di scv_init_sllq_255 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 255LL, 0LL }));
const ScvV2di scv_init_sllq_256 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 256LL, 0LL }));
const ScvV2di scv_init_sllq_hi_ignored = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 33LL, (long long)0xfedcba9876543210ULL }));
const ScvV2di scv_init_sllq_over32 = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 0x100000001LL, 0LL }));
const ScvV2di scv_init_sllq_max = __builtin_ia32_psllq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ -1LL, -1LL }));

const ScvV2di scv_init_srlq_0 = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 0LL, 0LL }));
const ScvV2di scv_init_srlq_1 = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 1LL, 0LL }));
const ScvV2di scv_init_srlq_32 = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 32LL, 0LL }));
const ScvV2di scv_init_srlq_63 = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 63LL, 0LL }));
const ScvV2di scv_init_srlq_64 = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 64LL, 0LL }));
const ScvV2di scv_init_srlq_hi_ignored = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 17LL, -1LL }));
const ScvV2di scv_init_srlq_over32 = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 0x100000001LL, 0LL }));
const ScvV2di scv_init_srlq_sign64 = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ LLONG_MIN, 0LL }));

const ScvV8hi scv_init_nested_w = __builtin_ia32_psraw128(__builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 4LL, 99LL })), ((ScvV2di){ 2LL, 77LL }));
const ScvV4si scv_init_nested_d = __builtin_ia32_psrad128(__builtin_ia32_pslld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 5LL, -1LL })), ((ScvV2di){ 3LL, -2LL }));
const ScvV2di scv_init_nested_q = __builtin_ia32_psllq128(__builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 33LL, 1LL })), ((ScvV2di){ 5LL, 2LL }));
const __m128i scv_init_m128i_w = (__m128i)__builtin_ia32_psllw128((__m128i){ 0x0003000180010002LL, (long long)0x7fff1234ffff0005ULL }, (__m128i){ 2LL, 99LL });
const __m128i scv_init_m128i_d = (__m128i)__builtin_ia32_psrad128((__m128i){ 0x0000000300000001LL, (long long)0x800000017fffffffULL }, (__m128i){ 4LL, 88LL });
const __m128i scv_init_m128i_q = __builtin_ia32_psllq128((__m128i){ 0x0000000300000001LL, (long long)0x800000017fffffffULL }, (__m128i){ 32LL, 77LL });
const ScvV8hi scv_init_const_var = __builtin_ia32_psraw128(scv_const_base_w, scv_const_cnt_3);
const ScvV4si scv_init_vec_arith = __builtin_ia32_pslld128(((ScvV4si){ 1, -2, 0x10000000, 7 }) + ((ScvV4si){ 3, -4, 0x20000000, -9 }), ((ScvV2di){ 2LL, 0LL }));
const ScvV2di scv_init_cnt_arith = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 10LL, 100LL }) + ((ScvV2di){ 23LL, -50LL }));
const ScvV8hi scv_init_v4sf = __builtin_ia32_psrlw128((ScvV4sf){ 1.5f, -2.25f, 0.0f, 1024.5f }, ((ScvV2di){ 4LL, 0LL }));
const ScvV4si scv_init_v2df = __builtin_ia32_psrad128((ScvV2df){ -3.5, 42.125 }, ((ScvV2di){ 3LL, -1LL }));
const ScvV2di scv_init_v16qi = __builtin_ia32_psllq128((ScvV16qi){ 1, 2, 3, -128, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 127 }, ((ScvV2di){ 34LL, 0LL }));
__extension__ typedef unsigned __int128 ScvU128;
const ScvV8hi scv_init_i128 = __builtin_ia32_psllw128(
    (ScvV8hi)(((ScvU128)0x0123456789abcdefULL << 64) | 0xfedcba9876543210ULL),
    (ScvV8hi)(((ScvU128)0xffffffffffffffffULL << 64) | 3ULL));
const ScvV4si scv_init_post_arith = __builtin_ia32_pslld128(((ScvV4si){ 1, 2, 3, 4 }), ((ScvV2di){ 3LL, 0LL })) + ((ScvV4si){ 10, 20, 30, 40 });
static const struct
{
    ScvV2di v;
    ScvV2di c;
} scv_const_box = { { -8LL, 0x123456789abcdef0LL }, { 32LL, -1LL } };
const ScvV2di scv_init_const_field = __builtin_ia32_psrlq128(scv_const_box.v, scv_const_box.c);
static const union
{
    int a;
    ScvV8hi v;
} scv_const_union = { .v = { 1, -2, 3, -4, 5, -6, 7, -8 } };
const ScvV8hi scv_init_const_union = __builtin_ia32_psraw128(scv_const_union.v, ((ScvV2di){ 1LL, 0LL }));
const ScvInitPack scv_init_pack = {
    .w = __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 2LL, 55LL })),
    .d = __builtin_ia32_psrad128(BUSTER_SCV_D_BASE, ((ScvV2di){ 5LL, 66LL })),
    .q = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 33LL, 77LL })),
};
const ScvV8hi scv_init_arr[2] = {
    __builtin_ia32_psllw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 1LL, 0LL })),
    __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 0x100000001LL, 0LL })),
};

ScvV2di scv_local_static(void)
{
    static const ScvV8hi w = __builtin_ia32_psraw128(BUSTER_SCV_W_BASE, ((ScvV2di){ 3LL, -1LL }));
    static const ScvV4si d = __builtin_ia32_pslld128(BUSTER_SCV_D_BASE, ((ScvV2di){ 5LL, -1LL }));
    static const ScvV2di q = __builtin_ia32_psrlq128(BUSTER_SCV_Q_BASE, ((ScvV2di){ 0x100000001LL, 0LL }));
    return (((ScvV2di)w) ^ ((ScvV2di)d)) ^ q;
}

ScvV8hi scv_psllw(ScvV8hi a, ScvV8hi c)
{
    return __builtin_ia32_psllw128(a, c);
}

ScvV8hi scv_psrlw(ScvV8hi a, ScvV8hi c)
{
    return __builtin_ia32_psrlw128(a, c);
}

ScvV8hi scv_psraw(ScvV8hi a, ScvV8hi c)
{
    return __builtin_ia32_psraw128(a, c);
}

ScvV4si scv_pslld(ScvV4si a, ScvV4si c)
{
    return __builtin_ia32_pslld128(a, c);
}

ScvV4si scv_psrld(ScvV4si a, ScvV4si c)
{
    return __builtin_ia32_psrld128(a, c);
}

ScvV4si scv_psrad(ScvV4si a, ScvV4si c)
{
    return __builtin_ia32_psrad128(a, c);
}

ScvV2di scv_psllq(ScvV2di a, ScvV2di c)
{
    return __builtin_ia32_psllq128(a, c);
}

ScvV2di scv_psrlq(ScvV2di a, ScvV2di c)
{
    return __builtin_ia32_psrlq128(a, c);
}

__m128i scv_wrap_sllw(__m128i a, __m128i c)
{
    return _mm_sll_epi16(a, c);
}

__m128i scv_wrap_srlw(__m128i a, __m128i c)
{
    return _mm_srl_epi16(a, c);
}

__m128i scv_wrap_sraw(__m128i a, __m128i c)
{
    return _mm_sra_epi16(a, c);
}

__m128i scv_wrap_slld(__m128i a, __m128i c)
{
    return _mm_sll_epi32(a, c);
}

__m128i scv_wrap_srld(__m128i a, __m128i c)
{
    return _mm_srl_epi32(a, c);
}

__m128i scv_wrap_srad(__m128i a, __m128i c)
{
    return _mm_sra_epi32(a, c);
}

__m128i scv_wrap_sllq(__m128i a, __m128i c)
{
    return _mm_sll_epi64(a, c);
}

__m128i scv_wrap_srlq(__m128i a, __m128i c)
{
    return _mm_srl_epi64(a, c);
}

void scv_const_w(__m128i a, __m128i* out)
{
    out[0] = _mm_sll_epi16(a, (__m128i){ 0LL, -1LL });
    out[1] = _mm_sll_epi16(a, (__m128i){ 7LL, -1LL });
    out[2] = _mm_sll_epi16(a, (__m128i){ 16LL, 0LL });
    out[3] = _mm_sll_epi16(a, (__m128i){ 0x10001LL, 0LL });
    out[4] = _mm_sll_epi16(a, (__m128i){ 0x100000001LL, 0LL });
    out[5] = _mm_srl_epi16(a, (__m128i){ 15LL, 99LL });
    out[6] = _mm_srl_epi16(a, (__m128i){ 0x100000001LL, 0LL });
    out[7] = _mm_sra_epi16(a, (__m128i){ 15LL, 99LL });
    out[8] = _mm_sra_epi16(a, (__m128i){ 16LL, 0LL });
    out[9] = _mm_sra_epi16(a, (__m128i){ 0x100000001LL, 0LL });
    out[10] = _mm_sra_epi16(a, (__m128i){ -1LL, 0LL });
}

void scv_const_d(__m128i a, __m128i* out)
{
    out[0] = _mm_sll_epi32(a, (__m128i){ 0LL, -1LL });
    out[1] = _mm_sll_epi32(a, (__m128i){ 31LL, -1LL });
    out[2] = _mm_sll_epi32(a, (__m128i){ 32LL, 0LL });
    out[3] = _mm_sll_epi32(a, (__m128i){ 0x100000001LL, 0LL });
    out[4] = _mm_srl_epi32(a, (__m128i){ 31LL, 99LL });
    out[5] = _mm_srl_epi32(a, (__m128i){ 0x100000001LL, 0LL });
    out[6] = _mm_sra_epi32(a, (__m128i){ 31LL, 99LL });
    out[7] = _mm_sra_epi32(a, (__m128i){ 32LL, 0LL });
    out[8] = _mm_sra_epi32(a, (__m128i){ 0x100000001LL, 0LL });
    out[9] = _mm_sra_epi32(a, (__m128i){ LLONG_MIN, 0LL });
}

void scv_const_q(__m128i a, __m128i* out)
{
    out[0] = _mm_sll_epi64(a, (__m128i){ 0LL, -1LL });
    out[1] = _mm_sll_epi64(a, (__m128i){ 32LL, -1LL });
    out[2] = _mm_sll_epi64(a, (__m128i){ 63LL, 99LL });
    out[3] = _mm_sll_epi64(a, (__m128i){ 64LL, 0LL });
    out[4] = _mm_sll_epi64(a, (__m128i){ 0x100000001LL, 0LL });
    out[5] = _mm_srl_epi64(a, (__m128i){ 32LL, -1LL });
    out[6] = _mm_srl_epi64(a, (__m128i){ 63LL, 99LL });
    out[7] = _mm_srl_epi64(a, (__m128i){ 64LL, 0LL });
    out[8] = _mm_srl_epi64(a, (__m128i){ 0x100000001LL, 0LL });
    out[9] = _mm_srl_epi64(a, (__m128i){ -1LL, 0LL });
}

ScvV8hi scv_conv_w(ScvV8hu u8, __m128i m, ScvV16qi b16, ScvV4sf f4, ScvV2df d2, ScvV2du cnt)
{
    const ScvV8hi r0 = __builtin_ia32_psllw128(u8, cnt);
    const ScvV8hi r1 = __builtin_ia32_psrlw128(m, cnt);
    const ScvV8hi r2 = __builtin_ia32_psraw128(b16, cnt);
    const ScvV8hi r3 = __builtin_ia32_psllw128(f4, cnt);
    const ScvV8hi r4 = __builtin_ia32_psraw128(d2, cnt);
    return ((r0 ^ r1) ^ (r2 ^ r3)) ^ r4;
}

ScvV4si scv_conv_d(ScvV4su u4, __m128i m, ScvV8hi w8, ScvV4sf f4, ScvV2df d2, ScvV16qi cnt)
{
    const ScvV4si r0 = __builtin_ia32_pslld128(u4, cnt);
    const ScvV4si r1 = __builtin_ia32_psrld128(m, cnt);
    const ScvV4si r2 = __builtin_ia32_psrad128(w8, cnt);
    const ScvV4si r3 = __builtin_ia32_pslld128(f4, cnt);
    const ScvV4si r4 = __builtin_ia32_psrad128(d2, cnt);
    return ((r0 ^ r1) ^ (r2 ^ r3)) ^ r4;
}

ScvV2di scv_conv_q(ScvV2du u2, __m128i m, ScvV4si i4, ScvV4sf f4, ScvV2df d2, ScvV8hu cnt)
{
    const ScvV2di r0 = __builtin_ia32_psllq128(u2, cnt);
    const ScvV2di r1 = __builtin_ia32_psrlq128(m, cnt);
    const ScvV2di r2 = __builtin_ia32_psllq128(i4, cnt);
    const ScvV2di r3 = __builtin_ia32_psrlq128(f4, cnt);
    const ScvV2di r4 = __builtin_ia32_psllq128(d2, cnt);
    return ((r0 ^ r1) ^ (r2 ^ r3)) ^ r4;
}

__m128i scv_self_shift(__m128i x)
{
    const __m128i a = _mm_sll_epi16(x, x);
    const __m128i b = _mm_sra_epi32(x, x);
    const __m128i c = _mm_srl_epi64(x, x);
    return _mm_xor_si128(_mm_xor_si128(a, b), c);
}

static ScvV8hi scv_bump_w(ScvV8hi* state, unsigned* calls)
{
    *calls += 1u;
    const ScvV8hi cur = *state;
    const ScvV8hi step = { 1, 2, 3, 4, 5, 6, 7, 8 };
    *state = cur ^ step;
    return cur;
}

static ScvV4si scv_bump_d(ScvV4si* state, unsigned* calls)
{
    *calls += 1u;
    const ScvV4si cur = *state;
    const ScvV4si step = { 0x0101, 0x0202, 0x0404, 0x0808 };
    *state = cur ^ step;
    return cur;
}

static ScvV2di scv_bump_q(ScvV2di* state, unsigned* calls)
{
    *calls += 1u;
    const ScvV2di cur = *state;
    const ScvV2di step = { 0x01010101LL, 0x02020202LL };
    *state = cur ^ step;
    return cur;
}

void scv_eval_once_w(
    ScvV8hi a, ScvV8hi c, ScvV8hi* vec_state, ScvV8hi* cnt_state, volatile ScvV8hi* vval, volatile ScvV8hi* vcnt,
    unsigned* vec_calls, unsigned* cnt_calls, ScvV8hi* out)
{
    out[0] = __builtin_ia32_psllw128(scv_bump_w(vec_state, vec_calls), ((ScvV2di){ 0x100000001LL, 0LL }));
    out[1] = __builtin_ia32_psrlw128(scv_bump_w(vec_state, vec_calls), ((ScvV2di){ 16LL, 0LL }));
    out[2] = __builtin_ia32_psraw128(scv_bump_w(vec_state, vec_calls), c);
    out[3] = __builtin_ia32_psllw128(a, scv_bump_w(cnt_state, cnt_calls));
    out[4] = __builtin_ia32_psraw128(a, scv_bump_w(cnt_state, cnt_calls));
    out[5] = (ScvV8hi)_mm_srl_epi16((__m128i)(*vval), (__m128i)c);
    out[6] = (ScvV8hi)_mm_sra_epi16((__m128i)a, (__m128i)(*vcnt));
}

void scv_eval_once_d(
    ScvV4si a, ScvV4si c, ScvV4si* vec_state, ScvV4si* cnt_state, volatile ScvV4si* vval, volatile ScvV4si* vcnt,
    unsigned* vec_calls, unsigned* cnt_calls, ScvV4si* out)
{
    out[0] = __builtin_ia32_pslld128(scv_bump_d(vec_state, vec_calls), ((ScvV2di){ 0x100000001LL, 0LL }));
    out[1] = __builtin_ia32_psrld128(scv_bump_d(vec_state, vec_calls), ((ScvV2di){ 32LL, 0LL }));
    out[2] = __builtin_ia32_psrad128(scv_bump_d(vec_state, vec_calls), c);
    out[3] = __builtin_ia32_pslld128(a, scv_bump_d(cnt_state, cnt_calls));
    out[4] = __builtin_ia32_psrad128(a, scv_bump_d(cnt_state, cnt_calls));
    out[5] = (ScvV4si)_mm_srl_epi32((__m128i)(*vval), (__m128i)c);
    out[6] = (ScvV4si)_mm_sra_epi32((__m128i)a, (__m128i)(*vcnt));
}

void scv_eval_once_q(
    ScvV2di a, ScvV2di c, ScvV2di* vec_state, ScvV2di* cnt_state, volatile ScvV2di* vval, volatile ScvV2di* vcnt,
    unsigned* vec_calls, unsigned* cnt_calls, ScvV2di* out)
{
    out[0] = __builtin_ia32_psllq128(scv_bump_q(vec_state, vec_calls), ((ScvV2di){ 0x100000001LL, 0LL }));
    out[1] = __builtin_ia32_psrlq128(scv_bump_q(vec_state, vec_calls), ((ScvV2di){ 64LL, 0LL }));
    out[2] = __builtin_ia32_psllq128(scv_bump_q(vec_state, vec_calls), c);
    out[3] = __builtin_ia32_psrlq128(a, scv_bump_q(cnt_state, cnt_calls));
    out[4] = (ScvV2di)_mm_sll_epi64((__m128i)(*vval), (__m128i)c);
    out[5] = (ScvV2di)_mm_srl_epi64((__m128i)a, (__m128i)(*vcnt));
}

unsigned scv_eval_once_both(__m128i a, __m128i c, __m128i* out)
{
    __m128i vecs[2];
    __m128i cnts[2];
    vecs[0] = a;
    vecs[1] = a;
    cnts[0] = c;
    cnts[1] = c;
    unsigned vi = 0u;
    unsigned ci = 0u;
    unsigned vtot = 0u;
    unsigned ctot = 0u;
    out[0] = _mm_sll_epi16(vecs[vi++], cnts[ci++]);
    out[1] = _mm_srl_epi16(vecs[vi++], cnts[ci++]);
    vtot += vi;
    ctot += ci;
    vi = 0u;
    ci = 0u;
    out[2] = _mm_sra_epi16(vecs[vi++], cnts[ci++]);
    out[3] = _mm_sll_epi32(vecs[vi++], cnts[ci++]);
    vtot += vi;
    ctot += ci;
    vi = 0u;
    ci = 0u;
    out[4] = _mm_srl_epi32(vecs[vi++], cnts[ci++]);
    out[5] = _mm_sra_epi32(vecs[vi++], cnts[ci++]);
    vtot += vi;
    ctot += ci;
    vi = 0u;
    ci = 0u;
    out[6] = _mm_sll_epi64(vecs[vi++], cnts[ci++]);
    out[7] = _mm_srl_epi64(vecs[vi++], cnts[ci++]);
    vtot += vi;
    ctot += ci;
    return (vtot << 8) | ctot;
}

unsigned long scv_uneval_once(ScvV2di* vec_state, unsigned* calls)
{
    unsigned long sum = 0UL;
    sum += sizeof(__builtin_ia32_psllw128(scv_bump_q(vec_state, calls), scv_bump_q(vec_state, calls)));
    sum += sizeof(__builtin_ia32_psraw128(scv_bump_q(vec_state, calls), scv_bump_q(vec_state, calls)));
    sum += sizeof(__builtin_ia32_pslld128(scv_bump_q(vec_state, calls), scv_bump_q(vec_state, calls)));
    sum += _Alignof(__typeof__(__builtin_ia32_psrad128(scv_bump_q(vec_state, calls), scv_bump_q(vec_state, calls))));
    sum += sizeof(__builtin_ia32_psllq128(scv_bump_q(vec_state, calls), scv_bump_q(vec_state, calls)));
    sum += (unsigned long)_Generic(__builtin_ia32_psllw128(scv_bump_q(vec_state, calls), scv_bump_q(vec_state, calls)), ScvV8hi: 10u, default: 0u);
    sum += (unsigned long)_Generic(__builtin_ia32_pslld128(scv_bump_q(vec_state, calls), scv_bump_q(vec_state, calls)), ScvV4si: 20u, default: 0u);
    sum += (unsigned long)_Generic(__builtin_ia32_psrlq128(scv_bump_q(vec_state, calls), scv_bump_q(vec_state, calls)), ScvV2di: 30u, ScvV2l: 1u, default: 0u);
    sum += (unsigned long)_Generic(_mm_sll_epi64((__m128i)scv_bump_q(vec_state, calls), (__m128i)scv_bump_q(vec_state, calls)), __m128i: 40u, default: 0u);
    return sum + (unsigned long)*calls;
}

__m128i scv_abi_many(
    __m128i v0, __m128i v1, __m128i v2, __m128i v3, __m128i v4, __m128i v5, __m128i v6, __m128i v7, __m128i v8, __m128i v9, __m128i c)
{
    const __m128i a = _mm_xor_si128(_mm_sll_epi16(v0, c), _mm_srl_epi16(v1, c));
    const __m128i b = _mm_xor_si128(_mm_sra_epi16(v2, c), _mm_sll_epi32(v3, c));
    const __m128i d = _mm_xor_si128(_mm_srl_epi32(v4, c), _mm_sra_epi32(v5, c));
    const __m128i e = _mm_xor_si128(_mm_sll_epi64(v6, c), _mm_srl_epi64(v7, c));
    const __m128i f = _mm_xor_si128(_mm_sra_epi16(v8, (__m128i){ 0x100000001LL, 0LL }), _mm_sll_epi64(v9, c));
    return _mm_xor_si128(_mm_xor_si128(a, b), _mm_xor_si128(_mm_xor_si128(d, e), f));
}

__m128i scv_deep(__m128i a, __m128i b, __m128i c0, __m128i c1, __m128i c2)
{
    const __m128i p0 = _mm_sll_epi16(a, c0);
    const __m128i p1 = _mm_sra_epi16(b, c1);
    const __m128i p2 = _mm_srl_epi32(_mm_xor_si128(a, b), c2);
    const __m128i p3 = _mm_sra_epi32(_mm_xor_si128(p0, p1), c0);
    const __m128i p4 = _mm_sll_epi64(_mm_xor_si128(p1, p2), c1);
    const __m128i p5 = _mm_srl_epi64(_mm_xor_si128(p2, p3), c2);
    return _mm_xor_si128(_mm_xor_si128(p0, p3), _mm_xor_si128(p4, p5));
}
