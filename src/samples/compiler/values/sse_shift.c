// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SSE2 128-bit scalar-count packed dword shift builtins (__builtin_ia32_pslldi128,
// __builtin_ia32_psrldi128, __builtin_ia32_psradi128) and public <emmintrin.h> wrappers
// (_mm_slli_epi32, _mm_srli_epi32, _mm_srai_epi32): feature queries, exact types,
// vector and scalar conversions, in-range and out-of-range counts (immediate and runtime),
// single evaluation, static constant initializers, register pressure, and SysV vector ABI (#6787).
#include "sse_shift.h"

#if !defined(__SSE__) || !__SSE__ || !defined(__SSE2__) || !__SSE2__
#error "baseline x86-64 must report __SSE__ and __SSE2__"
#endif
#if !defined(__has_builtin)
#error "__has_builtin must be defined"
#endif
#if !__has_builtin(__builtin_ia32_pslldi128) || !__has_builtin(__builtin_ia32_psrldi128) || !__has_builtin(__builtin_ia32_psradi128)
#error "SSE2 128-bit dword shift builtins must report 1 from __has_builtin"
#endif
#if __has_builtin(__builtin_ia32_pslldi1280) || __has_builtin(__builtin_ia32_psrldi128_extra) || __has_builtin(__builtin_ia32_psradi128x)
#error "a prefix match must report 0 from __has_builtin"
#endif

extern SsV4si ss_v4si_sample;
extern SsV4su ss_v4su_sample;
extern __m128i ss_m128i_sample;
extern SsV16qi ss_v16qi_sample;
extern SsV4sf ss_v4sf_sample;
extern SsV2df ss_v2df_sample;
extern int ss_count_sample;

// Exact return types: direct builtins return __v4si (4 x int); public wrappers return __m128i (2 x long long).
_Static_assert(_Generic(__builtin_ia32_pslldi128(ss_v4si_sample, 1), SsV4si: 1, SsV4su: 0, SsV2di: 0, default: 0), "pslldi128 type");
_Static_assert(_Generic(__builtin_ia32_psrldi128(ss_v4si_sample, 1), SsV4si: 1, SsV4su: 0, SsV2di: 0, default: 0), "psrldi128 type");
_Static_assert(_Generic(__builtin_ia32_psradi128(ss_v4si_sample, 1), SsV4si: 1, SsV4su: 0, SsV2di: 0, default: 0), "psradi128 type");
_Static_assert(_Generic(__builtin_ia32_pslldi128(ss_m128i_sample, ss_count_sample), SsV4si: 1, SsV2di: 0, default: 0), "pslldi128 conv type");
_Static_assert(_Generic(__builtin_ia32_psrldi128(ss_v16qi_sample, ss_count_sample), SsV4si: 1, SsV16qi: 0, default: 0), "psrldi128 conv type");
_Static_assert(_Generic(__builtin_ia32_psradi128(ss_v4sf_sample, ss_count_sample), SsV4si: 1, SsV4sf: 0, default: 0), "psradi128 conv type");
_Static_assert(_Generic(_mm_slli_epi32(ss_m128i_sample, 1), __m128i: 1, SsV4si: 0, default: 0), "_mm_slli_epi32 type");
_Static_assert(_Generic(_mm_srli_epi32(ss_m128i_sample, 1), __m128i: 1, SsV4si: 0, default: 0), "_mm_srli_epi32 type");
_Static_assert(_Generic(_mm_srai_epi32(ss_m128i_sample, 1), __m128i: 1, SsV4si: 0, default: 0), "_mm_srai_epi32 type");
_Static_assert(sizeof(__builtin_ia32_pslldi128(ss_v4si_sample, ss_count_sample)) == 16u, "pslldi128 size");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_psradi128(ss_v4si_sample, 1))) == 16u, "psradi128 align");
_Static_assert(sizeof(_mm_srli_epi32(ss_m128i_sample, ss_count_sample)) == 16u, "_mm_srli_epi32 size");

#define BUSTER_SS_KIND(e) _Generic((e), SsV4si: 1, SsV4su: 2, SsV2di: 3, SsV16qi: 4, SsV4sf: 5, SsV2df: 6, int: 7, default: 99)
#define BUSTER_SS_TYPED(e) { #e, BUSTER_SS_KIND(e), sizeof(e), _Alignof(__typeof__(e)) }

const SsTyped ss_typed[] = {
    BUSTER_SS_TYPED(__builtin_ia32_pslldi128(ss_v4si_sample, 2)),
    BUSTER_SS_TYPED(__builtin_ia32_psrldi128(ss_v4si_sample, 2)),
    BUSTER_SS_TYPED(__builtin_ia32_psradi128(ss_v4si_sample, 2)),
    BUSTER_SS_TYPED(__builtin_ia32_pslldi128(ss_v4su_sample, ss_count_sample)),
    BUSTER_SS_TYPED(__builtin_ia32_psrldi128(ss_m128i_sample, 32)),
    BUSTER_SS_TYPED(__builtin_ia32_psradi128(ss_v2df_sample, -1)),
    BUSTER_SS_TYPED(__builtin_ia32_pslldi128(ss_v4si_sample, 2)[0]),
    BUSTER_SS_TYPED(_mm_slli_epi32(ss_m128i_sample, 2)),
    BUSTER_SS_TYPED(_mm_srli_epi32(ss_m128i_sample, 2)),
    BUSTER_SS_TYPED(_mm_srai_epi32(ss_m128i_sample, 2)),
    { 0, 0, 0, 0 },
};

// Constant static vector initializers (Clang-compatible folding of direct shift builtins).
static const SsV4si ss_const_base = { 0x12345678, (int)0x80000001u, -1, 0x7fffffff };
const SsV4si ss_init_sll_0 = __builtin_ia32_pslldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 0);
const SsV4si ss_init_sll_2 = __builtin_ia32_pslldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 2);
const SsV4si ss_init_sll_31 = __builtin_ia32_pslldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 31);
const SsV4si ss_init_sll_32 = __builtin_ia32_pslldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 32);
const SsV4si ss_init_sll_255 = __builtin_ia32_pslldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 255);
const SsV4si ss_init_sll_256 = __builtin_ia32_pslldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 256);
const SsV4si ss_init_sll_neg1 = __builtin_ia32_pslldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, -1);
const SsV4si ss_init_srl_1 = __builtin_ia32_psrldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 1);
const SsV4si ss_init_srl_31 = __builtin_ia32_psrldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 31);
const SsV4si ss_init_srl_32 = __builtin_ia32_psrldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 32);
const SsV4si ss_init_srl_256 = __builtin_ia32_psrldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 256);
const SsV4si ss_init_srl_neg1 = __builtin_ia32_psrldi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, -1);
const SsV4si ss_init_sra_1 = __builtin_ia32_psradi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 1);
const SsV4si ss_init_sra_31 = __builtin_ia32_psradi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 31);
const SsV4si ss_init_sra_32 = __builtin_ia32_psradi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 32);
const SsV4si ss_init_sra_255 = __builtin_ia32_psradi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 255);
const SsV4si ss_init_sra_256 = __builtin_ia32_psradi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, 256);
const SsV4si ss_init_sra_neg1 = __builtin_ia32_psradi128((SsV4si){ 0x12345678, (int)0x80000001u, -1, 0x7fffffff }, -1);
const SsV4si ss_init_nested = __builtin_ia32_psradi128(__builtin_ia32_pslldi128((SsV4si){ 0x01234567, (int)0x89abcdefu, -17, 42 }, 4), 2);
const __m128i ss_init_m128i = (__m128i)__builtin_ia32_pslldi128((__m128i){ 0x0000000300000001LL, (long long)0x800000017fffffffULL }, 1);
const SsV4si ss_init_const_var = __builtin_ia32_psrldi128(ss_const_base, 3.9);
const SsV4si ss_init_vec_arith = __builtin_ia32_pslldi128((SsV4si){ 1, -2, 0x10000000, 7 } + (SsV4si){ 3, -4, 0x20000000, -9 }, 2);
const SsV4si ss_init_vec_xor = __builtin_ia32_psradi128((SsV4si){ (int)0x80000000u, 0x40000000, -1, 0 } ^ (SsV4si){ 1, 2, 4, 8 }, 1);
const SsV4si ss_init_v4sf = __builtin_ia32_psrldi128((SsV4sf){ 1.5f, -2.25f, 0.0f, 1024.5f }, 4);
const SsV4si ss_init_v4sf_arith = __builtin_ia32_psrldi128((SsV4sf){ 1.0f, -2.0f, 3.0f, 4.0f } + (SsV4sf){ 0.5f, -0.25f, 0.75f, 0.125f }, 1);
const SsV4si ss_init_v2df = __builtin_ia32_psradi128((SsV2df){ -3.5, 42.125 }, 3);
const SsV4si ss_init_v16qi = __builtin_ia32_pslldi128((SsV16qi){ 1, 2, 3, -128, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 127 }, 2);
const SsV4si ss_init_v4su = __builtin_ia32_psrldi128((SsV4su){ 0xf0000001u, 0x00ff00ffu, 0x80000000u, 0x12345678u }, 5);
__extension__ typedef unsigned __int128 SsU128;
const SsV4si ss_init_i128 = __builtin_ia32_pslldi128((SsV4si)(((SsU128)0x0123456789abcdefULL << 64) | 0xfedcba9876543210ULL), 1);
const SsV4si ss_init_post_arith = __builtin_ia32_pslldi128((SsV4si){ 1, 2, 3, 4 }, 3) + (SsV4si){ 10, 20, 30, 40 };
static const struct
{
    SsV4si v;
} ss_const_box = { { -8, 16, -32, 64 } };
const SsV4si ss_init_const_field = __builtin_ia32_psradi128(ss_const_box.v, 2);
static const union
{
    int a;
    SsV4si v;
} ss_const_union = { .v = { 1, -2, 3, -4 } };
const SsV4si ss_init_const_union = __builtin_ia32_psradi128(ss_const_union.v, 1);

SsV4si ss_local_static(void)
{
    static const SsV4si a = __builtin_ia32_pslldi128((SsV4si){ 3, -5, 0x40000000, (int)0x80000001u }, 2);
    static const SsV4si b = __builtin_ia32_psrldi128((SsV4si){ 3, -5, 0x40000000, (int)0x80000001u }, 1);
    static const SsV4si c = __builtin_ia32_psradi128((SsV4si){ 3, -5, 0x40000000, (int)0x80000001u }, 256);
    return (a ^ b) ^ c;
}

SsV4si ss_builtin_sll(SsV4si a, int c)
{
    return __builtin_ia32_pslldi128(a, c);
}

SsV4si ss_builtin_srl(SsV4si a, int c)
{
    return __builtin_ia32_psrldi128(a, c);
}

SsV4si ss_builtin_sra(SsV4si a, int c)
{
    return __builtin_ia32_psradi128(a, c);
}

__m128i ss_wrap_sll(__m128i a, int c)
{
    return _mm_slli_epi32(a, c);
}

__m128i ss_wrap_srl(__m128i a, int c)
{
    return _mm_srli_epi32(a, c);
}

__m128i ss_wrap_sra(__m128i a, int c)
{
    return _mm_srai_epi32(a, c);
}

__m128i ss_wrap_sll_imm2(__m128i a)
{
    return _mm_slli_epi32(a, 2);
}

__m128i ss_wrap_srl_imm256(__m128i a)
{
    return _mm_srli_epi32(a, 256);
}

__m128i ss_wrap_sra_imm_neg1(__m128i a)
{
    return _mm_srai_epi32(a, -1);
}

void ss_imm_builtin_all(SsV4si a, SsV4si* out)
{
    out[0] = __builtin_ia32_pslldi128(a, 0);
    out[1] = __builtin_ia32_pslldi128(a, 1);
    out[2] = __builtin_ia32_pslldi128(a, 31);
    out[3] = __builtin_ia32_pslldi128(a, 32);
    out[4] = __builtin_ia32_pslldi128(a, 33);
    out[5] = __builtin_ia32_pslldi128(a, 255);
    out[6] = __builtin_ia32_pslldi128(a, 256);
    out[7] = __builtin_ia32_pslldi128(a, -1);

    out[8] = __builtin_ia32_psrldi128(a, 0);
    out[9] = __builtin_ia32_psrldi128(a, 1);
    out[10] = __builtin_ia32_psrldi128(a, 31);
    out[11] = __builtin_ia32_psrldi128(a, 32);
    out[12] = __builtin_ia32_psrldi128(a, 33);
    out[13] = __builtin_ia32_psrldi128(a, 255);
    out[14] = __builtin_ia32_psrldi128(a, 256);
    out[15] = __builtin_ia32_psrldi128(a, -1);

    out[16] = __builtin_ia32_psradi128(a, 0);
    out[17] = __builtin_ia32_psradi128(a, 1);
    out[18] = __builtin_ia32_psradi128(a, 31);
    out[19] = __builtin_ia32_psradi128(a, 32);
    out[20] = __builtin_ia32_psradi128(a, 33);
    out[21] = __builtin_ia32_psradi128(a, 255);
    out[22] = __builtin_ia32_psradi128(a, 256);
    out[23] = __builtin_ia32_psradi128(a, -1);
}

void ss_imm_wrap_all(__m128i a, __m128i* out)
{
    out[0] = _mm_slli_epi32(a, 0);
    out[1] = _mm_slli_epi32(a, 1);
    out[2] = _mm_slli_epi32(a, 31);
    out[3] = _mm_slli_epi32(a, 32);
    out[4] = _mm_slli_epi32(a, 33);
    out[5] = _mm_slli_epi32(a, 255);
    out[6] = _mm_slli_epi32(a, 256);
    out[7] = _mm_slli_epi32(a, -1);

    out[8] = _mm_srli_epi32(a, 0);
    out[9] = _mm_srli_epi32(a, 1);
    out[10] = _mm_srli_epi32(a, 31);
    out[11] = _mm_srli_epi32(a, 32);
    out[12] = _mm_srli_epi32(a, 33);
    out[13] = _mm_srli_epi32(a, 255);
    out[14] = _mm_srli_epi32(a, 256);
    out[15] = _mm_srli_epi32(a, -1);

    out[16] = _mm_srai_epi32(a, 0);
    out[17] = _mm_srai_epi32(a, 1);
    out[18] = _mm_srai_epi32(a, 31);
    out[19] = _mm_srai_epi32(a, 32);
    out[20] = _mm_srai_epi32(a, 33);
    out[21] = _mm_srai_epi32(a, 255);
    out[22] = _mm_srai_epi32(a, 256);
    out[23] = _mm_srai_epi32(a, -1);
}

SsV4si ss_vec_conv(SsV4su u4, __m128i m, SsV16qi b16, SsV4sf f4, SsV2df d2, int c)
{
    const SsV4si r0 = __builtin_ia32_pslldi128(u4, c);
    const SsV4si r1 = __builtin_ia32_psrldi128(m, c);
    const SsV4si r2 = __builtin_ia32_psradi128(b16, c);
    const SsV4si r3 = __builtin_ia32_pslldi128(f4, 3);
    const SsV4si r4 = __builtin_ia32_psrldi128(d2, 5);
    const SsV4si r5 = __builtin_ia32_psradi128(u4, 1);
    return ((r0 ^ r1) ^ (r2 ^ r3)) ^ (r4 ^ r5);
}

SsV4si ss_count_conv(
    SsV4si a, signed char sc, short ss, unsigned u, long sl, long long sll, unsigned long long ull, _Bool b, unsigned seed, const SsFields* f)
{
    const float fv = (float)((int)(seed & 63u) - 16) + 0.75f;
    const double dv = (double)(seed & 63u) + 0.25;
    SsV4si acc = __builtin_ia32_pslldi128(a, sc);
    acc ^= __builtin_ia32_psrldi128(a, ss);
    acc ^= __builtin_ia32_psradi128(a, u);
    acc ^= __builtin_ia32_pslldi128(a, sl);
    acc ^= __builtin_ia32_psrldi128(a, sll);
    acc ^= __builtin_ia32_psradi128(a, ull);
    acc ^= __builtin_ia32_pslldi128(a, b);
    acc ^= __builtin_ia32_psrldi128(a, fv);
    acc ^= __builtin_ia32_psradi128(a, dv);
    acc ^= __builtin_ia32_pslldi128(a, f->u3);
    acc ^= __builtin_ia32_psrldi128(a, f->s5);
    acc ^= __builtin_ia32_psradi128(a, f->u9);
    acc ^= __builtin_ia32_pslldi128(a, 0x100000002LL);
    return acc;
}

static SsV4si ss_vec_bump(SsV4si* state, unsigned* calls)
{
    *calls += 1u;
    const SsV4si cur = *state;
    const SsV4si step = { 0x11111111, 0x01010101, 0x00010001, 0x00000001 };
    *state = cur ^ step;
    return cur;
}

static int ss_cnt_bump(int* state, unsigned* calls)
{
    *calls += 1u;
    const int cur = *state;
    *state = (int)((unsigned)cur + 3u);
    return cur;
}

void ss_eval_once(
    SsV4si a, int c, SsV4si* vec_state, int* cnt_state, volatile int* vcnt, unsigned* vec_calls, unsigned* cnt_calls, SsV4si* out)
{
    // Every operand must be evaluated once, including when the shift count is constant and out of range.
    out[0] = __builtin_ia32_pslldi128(ss_vec_bump(vec_state, vec_calls), 32);
    out[1] = __builtin_ia32_psrldi128(ss_vec_bump(vec_state, vec_calls), 256);
    out[2] = __builtin_ia32_psradi128(ss_vec_bump(vec_state, vec_calls), -1);
    out[3] = (SsV4si)_mm_slli_epi32((__m128i)ss_vec_bump(vec_state, vec_calls), 255);
    out[4] = (SsV4si)_mm_srli_epi32((__m128i)ss_vec_bump(vec_state, vec_calls), -1);
    out[5] = (SsV4si)_mm_srai_epi32((__m128i)ss_vec_bump(vec_state, vec_calls), 33);
    out[6] = __builtin_ia32_pslldi128(ss_vec_bump(vec_state, vec_calls), c);
    out[7] = __builtin_ia32_psrldi128(ss_vec_bump(vec_state, vec_calls), c);
    out[8] = __builtin_ia32_psradi128(ss_vec_bump(vec_state, vec_calls), c);
    out[9] = __builtin_ia32_pslldi128(a, ss_cnt_bump(cnt_state, cnt_calls));
    out[10] = __builtin_ia32_psrldi128(a, ss_cnt_bump(cnt_state, cnt_calls));
    out[11] = __builtin_ia32_psradi128(a, ss_cnt_bump(cnt_state, cnt_calls));
    out[12] = (SsV4si)_mm_slli_epi32((__m128i)a, *vcnt);
    out[13] = (SsV4si)_mm_srli_epi32((__m128i)a, *vcnt);
    out[14] = (SsV4si)_mm_srai_epi32((__m128i)a, *vcnt);
}

unsigned long ss_uneval_once(SsV4si* vec_state, unsigned* calls)
{
    unsigned long sum = 0UL;
    sum += sizeof(__builtin_ia32_pslldi128(ss_vec_bump(vec_state, calls), 2));
    sum += sizeof(__builtin_ia32_psrldi128(ss_vec_bump(vec_state, calls), -1));
    sum += sizeof(__builtin_ia32_psradi128(ss_vec_bump(vec_state, calls), 256));
    sum += _Alignof(__typeof__(__builtin_ia32_pslldi128(ss_vec_bump(vec_state, calls), 32)));
    sum += (unsigned long)_Generic(__builtin_ia32_psradi128(ss_vec_bump(vec_state, calls), 1), SsV4si: 100u, default: 0u);
    sum += (unsigned long)_Generic(_mm_slli_epi32((__m128i)ss_vec_bump(vec_state, calls), 2), __m128i: 200u, default: 0u);
    return sum + (unsigned long)*calls;
}

__m128i ss_abi_many(
    __m128i v0, __m128i v1, __m128i v2, __m128i v3, __m128i v4, __m128i v5, __m128i v6, __m128i v7, __m128i v8, __m128i v9, int c)
{
    const __m128i a = _mm_xor_si128(_mm_slli_epi32(v0, c), _mm_srli_epi32(v1, c));
    const __m128i b = _mm_xor_si128(_mm_srai_epi32(v2, c), _mm_slli_epi32(v3, 3));
    const __m128i d = _mm_xor_si128(_mm_srli_epi32(v4, 5), _mm_srai_epi32(v5, 7));
    const __m128i e = _mm_xor_si128(_mm_slli_epi32(v6, 32), _mm_srli_epi32(v7, 256));
    const __m128i f = _mm_xor_si128(_mm_srai_epi32(v8, -1), _mm_slli_epi32(v9, c));
    return _mm_xor_si128(_mm_xor_si128(a, b), _mm_xor_si128(_mm_xor_si128(d, e), f));
}

SsV4si ss_deep(SsV4si a, SsV4si b, int c0, int c1, int c2)
{
    const SsV4si p0 = __builtin_ia32_pslldi128(a, c0);
    const SsV4si p1 = __builtin_ia32_psrldi128(b, c1);
    const SsV4si p2 = __builtin_ia32_psradi128(a ^ b, c2);
    const SsV4si p3 = (SsV4si)_mm_slli_epi32((__m128i)(p0 ^ p1), 1);
    const SsV4si p4 = (SsV4si)_mm_srli_epi32((__m128i)(p1 ^ p2), 2);
    const SsV4si p5 = (SsV4si)_mm_srai_epi32((__m128i)(p2 ^ p0), 3);
    const int k = (int)(((unsigned)c0 * 3u) ^ ((unsigned)c1 * 5u) ^ ((unsigned)c2 * 7u));
    const SsV4si kv = { k, k ^ 1, k ^ 2, k ^ 3 };
    return ((p0 ^ p3) ^ (p1 ^ p4)) ^ ((p2 ^ p5) ^ kv);
}
