// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SSE2 128-bit scalar-count packed word shift builtins (__builtin_ia32_psllwi128,
// __builtin_ia32_psrlwi128, __builtin_ia32_psrawi128) and public <emmintrin.h> wrappers
// (_mm_slli_epi16, _mm_srli_epi16, _mm_srai_epi16): feature queries, exact types,
// vector and scalar conversions, 16-bit shift boundaries (0, 1, 7, 15, 16, 17, 255, 256,
// negative, INT_MIN/MAX), per-lane saturation to zero or sign fill, single evaluation,
// static constant initializers (Clang-compatible; GCC rejects as non-constant),
// register pressure, and SysV vector ABI (#6846).
#include "sse_shift_w.h"
#include <limits.h>

#if !defined(__SSE__) || !__SSE__ || !defined(__SSE2__) || !__SSE2__
#error "baseline x86-64 must report __SSE__ and __SSE2__"
#endif
#if !defined(__has_builtin)
#error "__has_builtin must be defined"
#endif
#if !__has_builtin(__builtin_ia32_psllwi128) || !__has_builtin(__builtin_ia32_psrlwi128) || !__has_builtin(__builtin_ia32_psrawi128)
#error "SSE2 128-bit word shift builtins must report 1 from __has_builtin"
#endif
#if __has_builtin(__builtin_ia32_psllwi1280) || __has_builtin(__builtin_ia32_psrlwi128_extra) || __has_builtin(__builtin_ia32_psrawi128x)
#error "a prefix match must report 0 from __has_builtin"
#endif

extern SwV8hi sw_v8hi_sample;
extern SwV8hu sw_v8hu_sample;
extern __m128i sw_m128i_sample;
extern SwV4si sw_v4si_sample;
extern SwV16qi sw_v16qi_sample;
extern SwV4sf sw_v4sf_sample;
extern SwV2df sw_v2df_sample;
extern int sw_count_sample;

// Exact return types: direct builtins return __v8hi (8 x short); public wrappers return __m128i (2 x long long).
_Static_assert(_Generic(__builtin_ia32_psllwi128(sw_v8hi_sample, 1), SwV8hi: 1, SwV8hu: 0, SwV4si: 0, SwV2di: 0, default: 0), "psllwi128 type");
_Static_assert(_Generic(__builtin_ia32_psrlwi128(sw_v8hi_sample, 1), SwV8hi: 1, SwV8hu: 0, SwV4si: 0, SwV2di: 0, default: 0), "psrlwi128 type");
_Static_assert(_Generic(__builtin_ia32_psrawi128(sw_v8hi_sample, 1), SwV8hi: 1, SwV8hu: 0, SwV4si: 0, SwV2di: 0, default: 0), "psrawi128 type");
_Static_assert(_Generic(__builtin_ia32_psllwi128(sw_v8hi_sample, 1)[0], short: 1, unsigned short: 0, int: 0, default: 0), "psllwi128 lane");
_Static_assert(_Generic(__builtin_ia32_psrawi128(sw_v8hi_sample, 1)[7], short: 1, unsigned short: 0, int: 0, default: 0), "psrawi128 lane");
_Static_assert(_Generic(__builtin_ia32_psllwi128(sw_m128i_sample, sw_count_sample), SwV8hi: 1, SwV2di: 0, default: 0), "psllwi128 conv type");
_Static_assert(_Generic(__builtin_ia32_psrlwi128(sw_v16qi_sample, sw_count_sample), SwV8hi: 1, SwV16qi: 0, default: 0), "psrlwi128 conv type");
_Static_assert(_Generic(__builtin_ia32_psrawi128(sw_v4sf_sample, sw_count_sample), SwV8hi: 1, SwV4sf: 0, default: 0), "psrawi128 conv type");
_Static_assert(_Generic(__builtin_ia32_psllwi128(sw_v2df_sample, sw_count_sample), SwV8hi: 1, SwV2df: 0, default: 0), "psllwi128 df conv type");
_Static_assert(_Generic(_mm_slli_epi16(sw_m128i_sample, 1), __m128i: 1, SwV8hi: 0, default: 0), "_mm_slli_epi16 type");
_Static_assert(_Generic(_mm_srli_epi16(sw_m128i_sample, 1), __m128i: 1, SwV8hi: 0, default: 0), "_mm_srli_epi16 type");
_Static_assert(_Generic(_mm_srai_epi16(sw_m128i_sample, 1), __m128i: 1, SwV8hi: 0, default: 0), "_mm_srai_epi16 type");
_Static_assert(sizeof(__builtin_ia32_psllwi128(sw_v8hi_sample, sw_count_sample)) == 16u, "psllwi128 size");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_psrawi128(sw_v8hi_sample, 1))) == 16u, "psrawi128 align");
_Static_assert(sizeof(_mm_srli_epi16(sw_m128i_sample, sw_count_sample)) == 16u, "_mm_srli_epi16 size");

#define BUSTER_SW_KIND(e) \
    _Generic((e), SwV8hi: 1, SwV8hu: 2, SwV2di: 3, SwV4si: 4, SwV16qi: 5, SwV4sf: 6, SwV2df: 7, short: 8, unsigned short: 9, int: 10, default: 99)
#define BUSTER_SW_TYPED(e) { #e, BUSTER_SW_KIND(e), sizeof(e), _Alignof(__typeof__(e)) }

const SwTyped sw_typed[] = {
    BUSTER_SW_TYPED(__builtin_ia32_psllwi128(sw_v8hi_sample, 3)),
    BUSTER_SW_TYPED(__builtin_ia32_psrlwi128(sw_v8hi_sample, 3)),
    BUSTER_SW_TYPED(__builtin_ia32_psrawi128(sw_v8hi_sample, 3)),
    BUSTER_SW_TYPED(__builtin_ia32_psllwi128(sw_v8hu_sample, sw_count_sample)),
    BUSTER_SW_TYPED(__builtin_ia32_psrlwi128(sw_m128i_sample, 16)),
    BUSTER_SW_TYPED(__builtin_ia32_psrawi128(sw_v2df_sample, -1)),
    BUSTER_SW_TYPED(__builtin_ia32_psllwi128(sw_v8hi_sample, 3)[0]),
    BUSTER_SW_TYPED(__builtin_ia32_psrawi128(sw_v8hi_sample, 3)[7]),
    BUSTER_SW_TYPED(_mm_slli_epi16(sw_m128i_sample, 3)),
    BUSTER_SW_TYPED(_mm_srli_epi16(sw_m128i_sample, 3)),
    BUSTER_SW_TYPED(_mm_srai_epi16(sw_m128i_sample, 3)),
    { 0, 0, 0, 0 },
};

// Constant static vector initializers (Clang-compatible folding; GCC rejects as non-constant).
#define BUSTER_SW_BASE ((SwV8hi){ -2, 1, -32768, 0, 0x7fff, 0x1122, -13, -1 })
static const SwV8hi sw_const_base = { -2, 1, -32768, 0, 0x7fff, 0x1122, -13, -1 };
const SwV8hi sw_init_sll_0 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 0);
const SwV8hi sw_init_sll_1 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 1);
const SwV8hi sw_init_sll_7 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 7);
const SwV8hi sw_init_sll_15 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 15);
const SwV8hi sw_init_sll_16 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 16);
const SwV8hi sw_init_sll_17 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 17);
const SwV8hi sw_init_sll_255 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 255);
const SwV8hi sw_init_sll_256 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 256);
const SwV8hi sw_init_sll_neg1 = __builtin_ia32_psllwi128(BUSTER_SW_BASE, -1);
const SwV8hi sw_init_sll_intmin = __builtin_ia32_psllwi128(BUSTER_SW_BASE, INT_MIN);
const SwV8hi sw_init_sll_intmax = __builtin_ia32_psllwi128(BUSTER_SW_BASE, INT_MAX);
const SwV8hi sw_init_srl_0 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, 0);
const SwV8hi sw_init_srl_1 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, 1);
const SwV8hi sw_init_srl_7 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, 7);
const SwV8hi sw_init_srl_15 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, 15);
const SwV8hi sw_init_srl_16 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, 16);
const SwV8hi sw_init_srl_17 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, 17);
const SwV8hi sw_init_srl_255 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, 255);
const SwV8hi sw_init_srl_256 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, 256);
const SwV8hi sw_init_srl_neg1 = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, -1);
const SwV8hi sw_init_srl_intmin = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, INT_MIN);
const SwV8hi sw_init_srl_intmax = __builtin_ia32_psrlwi128(BUSTER_SW_BASE, INT_MAX);
const SwV8hi sw_init_sra_0 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 0);
const SwV8hi sw_init_sra_1 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 1);
const SwV8hi sw_init_sra_7 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 7);
const SwV8hi sw_init_sra_15 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 15);
const SwV8hi sw_init_sra_16 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 16);
const SwV8hi sw_init_sra_17 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 17);
const SwV8hi sw_init_sra_255 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 255);
const SwV8hi sw_init_sra_256 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 256);
const SwV8hi sw_init_sra_neg1 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, -1);
const SwV8hi sw_init_sra_intmin = __builtin_ia32_psrawi128(BUSTER_SW_BASE, INT_MIN);
const SwV8hi sw_init_sra_intmax = __builtin_ia32_psrawi128(BUSTER_SW_BASE, INT_MAX);
const SwV8hi sw_init_nested = __builtin_ia32_psrawi128(__builtin_ia32_psllwi128(BUSTER_SW_BASE, 4), 2);
const __m128i sw_init_m128i = (__m128i)__builtin_ia32_psllwi128((__m128i){ 0x0003000180017fffLL, (long long)0x8000ffff12345678ULL }, 1);
const SwV8hi sw_init_const_var = __builtin_ia32_psrlwi128(sw_const_base, 3.9);
const SwV8hi sw_init_trunc_cnt = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 0x100000002LL);
const SwV8hi sw_init_trunc_16 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 0x200000010LL);
const SwV8hi sw_init_trunc_neg1 = __builtin_ia32_psrawi128(BUSTER_SW_BASE, 0x1ffffffffLL);
const SwV8hi sw_init_complex_cnt = __builtin_ia32_psllwi128(BUSTER_SW_BASE, __builtin_complex(4.9, 100.0));
const SwV8hi sw_init_vec_arith = __builtin_ia32_psllwi128(
    ((SwV8hi){ 1, -2, 0x1000, 7, -100, 200, -300, 400 }) + ((SwV8hi){ 3, -4, 0x2000, -9, 50, -60, 70, -80 }), 2);
const SwV8hi sw_init_vec_xor = __builtin_ia32_psrawi128(
    ((SwV8hi){ -32768, 0x4000, -1, 0, 0x7fff, -16, 32, -64 }) ^ ((SwV8hi){ 1, 2, 4, 8, 16, 32, 64, 128 }), 1);
const SwV8hi sw_init_v4sf = __builtin_ia32_psrlwi128((SwV4sf){ 1.5f, -2.25f, 0.0f, 1024.5f }, 4);
const SwV8hi sw_init_v4sf_arith = __builtin_ia32_psrlwi128((SwV4sf){ 1.0f, -2.0f, 3.0f, 4.0f } + (SwV4sf){ 0.5f, -0.25f, 0.75f, 0.125f }, 1);
const SwV8hi sw_init_v2df = __builtin_ia32_psrawi128((SwV2df){ -3.5, 42.125 }, 3);
const SwV8hi sw_init_v16qi = __builtin_ia32_psllwi128((SwV16qi){ 1, 2, 3, -128, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 127 }, 2);
const SwV8hi sw_init_v8hu = __builtin_ia32_psrlwi128((SwV8hu){ 0xf001u, 0x00ffu, 0x8000u, 0x1234u, 0x5678u, 0x9abcu, 0xdef0u, 0xffffu }, 5);
const SwV8hi sw_init_v4su = __builtin_ia32_psrlwi128((SwV4su){ 0xf0000001u, 0x00ff00ffu, 0x80000000u, 0x12345678u }, 3);
__extension__ typedef unsigned __int128 SwU128;
const SwV8hi sw_init_i128 = __builtin_ia32_psllwi128((SwV8hi)(((SwU128)0x0123456789abcdefULL << 64) | 0xfedcba9876543210ULL), 1);
const SwV8hi sw_init_post_arith = __builtin_ia32_psllwi128(BUSTER_SW_BASE, 3) + ((SwV8hi){ 10, 20, 30, 40, 50, 60, 70, 80 });
static const struct
{
    SwV8hi v;
} sw_const_box = { { -8, 16, -32, 64, -128, 256, -512, 1024 } };
const SwV8hi sw_init_const_field = __builtin_ia32_psrawi128(sw_const_box.v, 2);
static const union
{
    int a;
    SwV8hi v;
} sw_const_union = { .v = { 1, -2, 3, -4, 5, -6, 7, -8 } };
const SwV8hi sw_init_const_union = __builtin_ia32_psrawi128(sw_const_union.v, 1);

SwV8hi sw_local_static(void)
{
    static const SwV8hi a = __builtin_ia32_psllwi128(((SwV8hi){ 3, -5, 0x4000, -32767, 1, -1, 0x1234, -0x1234 }), 2);
    static const SwV8hi b = __builtin_ia32_psrlwi128(((SwV8hi){ 3, -5, 0x4000, -32767, 1, -1, 0x1234, -0x1234 }), 1);
    static const SwV8hi c = __builtin_ia32_psrawi128(((SwV8hi){ 3, -5, 0x4000, -32767, 1, -1, 0x1234, -0x1234 }), 256);
    return (a ^ b) ^ c;
}

__m128i sw_repro(__m128i x, int n)
{
    return _mm_srai_epi16(x, n);
}

SwV8hi sw_builtin_sll(SwV8hi a, int c)
{
    return __builtin_ia32_psllwi128(a, c);
}

SwV8hi sw_builtin_srl(SwV8hi a, int c)
{
    return __builtin_ia32_psrlwi128(a, c);
}

SwV8hi sw_builtin_sra(SwV8hi a, int c)
{
    return __builtin_ia32_psrawi128(a, c);
}

__m128i sw_wrap_sll(__m128i a, int c)
{
    return _mm_slli_epi16(a, c);
}

__m128i sw_wrap_srl(__m128i a, int c)
{
    return _mm_srli_epi16(a, c);
}

__m128i sw_wrap_sra(__m128i a, int c)
{
    return _mm_srai_epi16(a, c);
}

__m128i sw_wrap_sll_imm7(__m128i a)
{
    return _mm_slli_epi16(a, 7);
}

__m128i sw_wrap_srl_imm16(__m128i a)
{
    return _mm_srli_epi16(a, 16);
}

__m128i sw_wrap_sra_imm256(__m128i a)
{
    return _mm_srai_epi16(a, 256);
}

__m128i sw_wrap_sra_imm_neg1(__m128i a)
{
    return _mm_srai_epi16(a, -1);
}

void sw_imm_builtin_all(SwV8hi a, SwV8hi* out)
{
    out[0] = __builtin_ia32_psllwi128(a, 0);
    out[1] = __builtin_ia32_psllwi128(a, 1);
    out[2] = __builtin_ia32_psllwi128(a, 7);
    out[3] = __builtin_ia32_psllwi128(a, 15);
    out[4] = __builtin_ia32_psllwi128(a, 16);
    out[5] = __builtin_ia32_psllwi128(a, 17);
    out[6] = __builtin_ia32_psllwi128(a, 255);
    out[7] = __builtin_ia32_psllwi128(a, 256);
    out[8] = __builtin_ia32_psllwi128(a, -1);

    out[9] = __builtin_ia32_psrlwi128(a, 0);
    out[10] = __builtin_ia32_psrlwi128(a, 1);
    out[11] = __builtin_ia32_psrlwi128(a, 7);
    out[12] = __builtin_ia32_psrlwi128(a, 15);
    out[13] = __builtin_ia32_psrlwi128(a, 16);
    out[14] = __builtin_ia32_psrlwi128(a, 17);
    out[15] = __builtin_ia32_psrlwi128(a, 255);
    out[16] = __builtin_ia32_psrlwi128(a, 256);
    out[17] = __builtin_ia32_psrlwi128(a, -1);

    out[18] = __builtin_ia32_psrawi128(a, 0);
    out[19] = __builtin_ia32_psrawi128(a, 1);
    out[20] = __builtin_ia32_psrawi128(a, 7);
    out[21] = __builtin_ia32_psrawi128(a, 15);
    out[22] = __builtin_ia32_psrawi128(a, 16);
    out[23] = __builtin_ia32_psrawi128(a, 17);
    out[24] = __builtin_ia32_psrawi128(a, 255);
    out[25] = __builtin_ia32_psrawi128(a, 256);
    out[26] = __builtin_ia32_psrawi128(a, -1);
}

void sw_imm_wrap_all(__m128i a, __m128i* out)
{
    out[0] = _mm_slli_epi16(a, 0);
    out[1] = _mm_slli_epi16(a, 1);
    out[2] = _mm_slli_epi16(a, 7);
    out[3] = _mm_slli_epi16(a, 15);
    out[4] = _mm_slli_epi16(a, 16);
    out[5] = _mm_slli_epi16(a, 17);
    out[6] = _mm_slli_epi16(a, 255);
    out[7] = _mm_slli_epi16(a, 256);
    out[8] = _mm_slli_epi16(a, -1);

    out[9] = _mm_srli_epi16(a, 0);
    out[10] = _mm_srli_epi16(a, 1);
    out[11] = _mm_srli_epi16(a, 7);
    out[12] = _mm_srli_epi16(a, 15);
    out[13] = _mm_srli_epi16(a, 16);
    out[14] = _mm_srli_epi16(a, 17);
    out[15] = _mm_srli_epi16(a, 255);
    out[16] = _mm_srli_epi16(a, 256);
    out[17] = _mm_srli_epi16(a, -1);

    out[18] = _mm_srai_epi16(a, 0);
    out[19] = _mm_srai_epi16(a, 1);
    out[20] = _mm_srai_epi16(a, 7);
    out[21] = _mm_srai_epi16(a, 15);
    out[22] = _mm_srai_epi16(a, 16);
    out[23] = _mm_srai_epi16(a, 17);
    out[24] = _mm_srai_epi16(a, 255);
    out[25] = _mm_srai_epi16(a, 256);
    out[26] = _mm_srai_epi16(a, -1);
}

SwV8hi sw_vec_conv(SwV8hu u8, __m128i m, SwV4si i4, SwV16qi b16, SwV4sf f4, SwV2df d2, int c)
{
    const SwV8hi r0 = __builtin_ia32_psllwi128(u8, c);
    const SwV8hi r1 = __builtin_ia32_psrlwi128(m, c);
    const SwV8hi r2 = __builtin_ia32_psrawi128(i4, c);
    const SwV8hi r3 = __builtin_ia32_psllwi128(b16, 3);
    const SwV8hi r4 = __builtin_ia32_psrlwi128(f4, 5);
    const SwV8hi r5 = __builtin_ia32_psrawi128(d2, 2);
    return ((r0 ^ r1) ^ (r2 ^ r3)) ^ (r4 ^ r5);
}

SwV8hi sw_count_conv(
    SwV8hi a, signed char sc, unsigned char uc, short ss, unsigned short us, unsigned u, long sl, long long sll, unsigned long long ull,
    _Bool b, unsigned seed, const SwFields* f)
{
    const float fv = (float)((int)(seed & 31u) - 8) + 0.75f;
    const double dv = (double)(seed & 31u) + 0.25;
    SwV8hi acc = __builtin_ia32_psllwi128(a, sc);
    acc ^= __builtin_ia32_psrlwi128(a, uc);
    acc ^= __builtin_ia32_psrawi128(a, ss);
    acc ^= __builtin_ia32_psllwi128(a, us);
    acc ^= __builtin_ia32_psrlwi128(a, u);
    acc ^= __builtin_ia32_psrawi128(a, sl);
    acc ^= __builtin_ia32_psllwi128(a, sll);
    acc ^= __builtin_ia32_psrlwi128(a, ull);
    acc ^= __builtin_ia32_psrawi128(a, b);
    acc ^= __builtin_ia32_psllwi128(a, fv);
    acc ^= __builtin_ia32_psrlwi128(a, dv);
    acc ^= __builtin_ia32_psrawi128(a, f->u3);
    acc ^= __builtin_ia32_psllwi128(a, f->s5);
    acc ^= __builtin_ia32_psrlwi128(a, f->u9);
    acc ^= __builtin_ia32_psllwi128(a, 0x100000002LL);
    acc ^= __builtin_ia32_psrlwi128(a, 0x100000010LL);
    acc ^= __builtin_ia32_psrawi128(a, 0x1ffffffffLL);
    return acc;
}

static SwV8hi sw_vec_bump(SwV8hi* state, unsigned* calls)
{
    *calls += 1u;
    const SwV8hi cur = *state;
    const SwV8hi step = { 0x1111, 0x0101, 0x0011, 0x1001, 0x2222, 0x0202, 0x0022, 0x2002 };
    *state = cur ^ step;
    return cur;
}

static int sw_cnt_bump(int* state, unsigned* calls)
{
    *calls += 1u;
    const int cur = *state;
    *state = (int)((unsigned)cur + 3u);
    return cur;
}

void sw_eval_once(
    SwV8hi a, int c, SwV8hi* vec_state, int* cnt_state, volatile int* vcnt, unsigned* vec_calls, unsigned* cnt_calls, SwV8hi* out)
{
    // Every operand must be evaluated once, including when the shift count is constant and out of range.
    out[0] = __builtin_ia32_psllwi128(sw_vec_bump(vec_state, vec_calls), 16);
    out[1] = __builtin_ia32_psrlwi128(sw_vec_bump(vec_state, vec_calls), 256);
    out[2] = __builtin_ia32_psrawi128(sw_vec_bump(vec_state, vec_calls), -1);
    out[3] = (SwV8hi)_mm_slli_epi16((__m128i)sw_vec_bump(vec_state, vec_calls), 255);
    out[4] = (SwV8hi)_mm_srli_epi16((__m128i)sw_vec_bump(vec_state, vec_calls), -1);
    out[5] = (SwV8hi)_mm_srai_epi16((__m128i)sw_vec_bump(vec_state, vec_calls), 256);
    out[6] = __builtin_ia32_psllwi128(sw_vec_bump(vec_state, vec_calls), c);
    out[7] = __builtin_ia32_psrlwi128(sw_vec_bump(vec_state, vec_calls), c);
    out[8] = __builtin_ia32_psrawi128(sw_vec_bump(vec_state, vec_calls), c);
    out[9] = __builtin_ia32_psllwi128(a, sw_cnt_bump(cnt_state, cnt_calls));
    out[10] = __builtin_ia32_psrlwi128(a, sw_cnt_bump(cnt_state, cnt_calls));
    out[11] = __builtin_ia32_psrawi128(a, sw_cnt_bump(cnt_state, cnt_calls));
    out[12] = (SwV8hi)_mm_slli_epi16((__m128i)a, *vcnt);
    out[13] = (SwV8hi)_mm_srli_epi16((__m128i)a, *vcnt);
    out[14] = (SwV8hi)_mm_srai_epi16((__m128i)a, *vcnt);
}

unsigned long sw_uneval_once(SwV8hi* vec_state, unsigned* calls)
{
    unsigned long sum = 0UL;
    sum += sizeof(__builtin_ia32_psllwi128(sw_vec_bump(vec_state, calls), 4));
    sum += sizeof(__builtin_ia32_psrlwi128(sw_vec_bump(vec_state, calls), -1));
    sum += sizeof(__builtin_ia32_psrawi128(sw_vec_bump(vec_state, calls), 256));
    sum += _Alignof(__typeof__(__builtin_ia32_psrawi128(sw_vec_bump(vec_state, calls), 16)));
    sum += (unsigned long)_Generic(__builtin_ia32_psllwi128(sw_vec_bump(vec_state, calls), 1), SwV8hi: 100u, SwV8hu: 1u, default: 0u);
    sum += (unsigned long)_Generic(_mm_srai_epi16((__m128i)sw_vec_bump(vec_state, calls), 4), __m128i: 200u, default: 0u);
    return sum + (unsigned long)*calls;
}

__m128i sw_abi_many(
    __m128i v0, __m128i v1, __m128i v2, __m128i v3, __m128i v4, __m128i v5, __m128i v6, __m128i v7, __m128i v8, __m128i v9, int c)
{
    const __m128i a = _mm_xor_si128(_mm_slli_epi16(v0, c), _mm_srli_epi16(v1, c));
    const __m128i b = _mm_xor_si128(_mm_srai_epi16(v2, c), _mm_slli_epi16(v3, 7));
    const __m128i d = _mm_xor_si128(_mm_srli_epi16(v4, 15), _mm_srai_epi16(v5, 16));
    const __m128i e = _mm_xor_si128(_mm_slli_epi16(v6, 256), _mm_srli_epi16(v7, -1));
    const __m128i f = _mm_xor_si128(_mm_srai_epi16(v8, -1), _mm_slli_epi16(v9, c));
    return _mm_xor_si128(_mm_xor_si128(a, b), _mm_xor_si128(_mm_xor_si128(d, e), f));
}

SwV8hi sw_deep(SwV8hi a, SwV8hi b, int c0, int c1, int c2)
{
    const SwV8hi p0 = __builtin_ia32_psllwi128(a, c0);
    const SwV8hi p1 = __builtin_ia32_psrlwi128(b, c1);
    const SwV8hi p2 = __builtin_ia32_psrawi128(__builtin_ia32_psllwi128(a ^ b, c2), c2);
    const SwV8hi p3 = (SwV8hi)_mm_slli_epi16((__m128i)(p0 ^ p1), 1);
    const SwV8hi p4 = (SwV8hi)_mm_srai_epi16((__m128i)(p1 ^ p2), 9);
    const short k = (short)((((unsigned)c0) * 3u) ^ (((unsigned)c1) * 5u) ^ (((unsigned)c2) * 7u));
    const SwV8hi kv = { k, (short)(k ^ 1), (short)(k ^ 2), (short)(k ^ 3), (short)(k ^ 4), (short)(k ^ 5), (short)(k ^ 6), (short)(k ^ 7) };
    return ((p0 ^ p3) ^ (p1 ^ p4)) ^ (p2 ^ kv);
}
