// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SSE2 128-bit scalar-count packed qword shift builtins (__builtin_ia32_psllqi128,
// __builtin_ia32_psrlqi128) and public <emmintrin.h> wrappers (_mm_slli_epi64,
// _mm_srli_epi64): feature queries, exact types, vector and scalar conversions,
// 64-bit shift boundaries (0, 1, 31, 32, 33, 63, 64, 65, 255, 256, negative, INT_MIN/MAX),
// single evaluation, static constant initializers (Clang-compatible; GCC rejects as
// non-constant), register pressure, and SysV vector ABI (#6832).
#include "sse_shift_q.h"
#include <limits.h>

#if !defined(__SSE__) || !__SSE__ || !defined(__SSE2__) || !__SSE2__
#error "baseline x86-64 must report __SSE__ and __SSE2__"
#endif
#if !defined(__has_builtin)
#error "__has_builtin must be defined"
#endif
#if !__has_builtin(__builtin_ia32_psllqi128) || !__has_builtin(__builtin_ia32_psrlqi128)
#error "SSE2 128-bit qword shift builtins must report 1 from __has_builtin"
#endif
#if __has_builtin(__builtin_ia32_psllqi1280) || __has_builtin(__builtin_ia32_psrlqi128_extra) || __has_builtin(__builtin_ia32_psraqi128)
#error "prefix matches and non-SSE2 psraqi128 must report 0 from __has_builtin"
#endif

extern SqV2di sq_v2di_sample;
extern SqV2du sq_v2du_sample;
extern __m128i sq_m128i_sample;
extern SqV4si sq_v4si_sample;
extern SqV16qi sq_v16qi_sample;
extern SqV4sf sq_v4sf_sample;
extern SqV2df sq_v2df_sample;
extern int sq_count_sample;

// Exact return types: direct builtins return __v2di (2 x long long, distinct from 2 x long);
// public wrappers return __m128i (also 2 x long long).
_Static_assert(_Generic(__builtin_ia32_psllqi128(sq_v2di_sample, 1), SqV2di: 1, SqV2l: 0, SqV2du: 0, SqV4si: 0, default: 0), "psllqi128 type");
_Static_assert(_Generic(__builtin_ia32_psrlqi128(sq_v2di_sample, 1), SqV2di: 1, SqV2l: 0, SqV2du: 0, SqV4si: 0, default: 0), "psrlqi128 type");
_Static_assert(_Generic(__builtin_ia32_psllqi128(sq_v2di_sample, 1)[0], long long: 1, long: 0, unsigned long long: 0, default: 0), "psllqi128 lane");
_Static_assert(_Generic(__builtin_ia32_psrlqi128(sq_v2di_sample, 1)[1], long long: 1, long: 0, unsigned long long: 0, default: 0), "psrlqi128 lane");
_Static_assert(_Generic(__builtin_ia32_psllqi128(sq_v4si_sample, sq_count_sample), SqV2di: 1, SqV4si: 0, default: 0), "psllqi128 conv type");
_Static_assert(_Generic(__builtin_ia32_psrlqi128(sq_v16qi_sample, sq_count_sample), SqV2di: 1, SqV16qi: 0, default: 0), "psrlqi128 conv type");
_Static_assert(_Generic(__builtin_ia32_psllqi128(sq_v4sf_sample, sq_count_sample), SqV2di: 1, SqV4sf: 0, default: 0), "psllqi128 fp conv type");
_Static_assert(_Generic(__builtin_ia32_psrlqi128(sq_v2df_sample, sq_count_sample), SqV2di: 1, SqV2df: 0, default: 0), "psrlqi128 df conv type");
_Static_assert(_Generic(_mm_slli_epi64(sq_m128i_sample, 1), __m128i: 1, SqV4si: 0, default: 0), "_mm_slli_epi64 type");
_Static_assert(_Generic(_mm_srli_epi64(sq_m128i_sample, 1), __m128i: 1, SqV4si: 0, default: 0), "_mm_srli_epi64 type");
_Static_assert(sizeof(__builtin_ia32_psllqi128(sq_v2di_sample, sq_count_sample)) == 16u, "psllqi128 size");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_psrlqi128(sq_v2di_sample, 1))) == 16u, "psrlqi128 align");
_Static_assert(sizeof(_mm_srli_epi64(sq_m128i_sample, sq_count_sample)) == 16u, "_mm_srli_epi64 size");

#define BUSTER_SQ_KIND(e)                                                                                                      \
    _Generic((e), SqV2di: 1, SqV2l: 2, SqV2du: 3, SqV4si: 4, SqV16qi: 5, SqV4sf: 6, SqV2df: 7, long long: 8, long: 9, default: 99)
#define BUSTER_SQ_TYPED(e) { #e, BUSTER_SQ_KIND(e), sizeof(e), _Alignof(__typeof__(e)) }

const SqTyped sq_typed[] = {
    BUSTER_SQ_TYPED(__builtin_ia32_psllqi128(sq_v2di_sample, 4)),
    BUSTER_SQ_TYPED(__builtin_ia32_psrlqi128(sq_v2di_sample, 4)),
    BUSTER_SQ_TYPED(__builtin_ia32_psllqi128(sq_v2du_sample, sq_count_sample)),
    BUSTER_SQ_TYPED(__builtin_ia32_psrlqi128(sq_v4si_sample, 64)),
    BUSTER_SQ_TYPED(__builtin_ia32_psllqi128(sq_v2df_sample, -1)),
    BUSTER_SQ_TYPED(__builtin_ia32_psllqi128(sq_v2di_sample, 4)[0]),
    BUSTER_SQ_TYPED(__builtin_ia32_psrlqi128(sq_v2di_sample, 4)[1]),
    BUSTER_SQ_TYPED(_mm_slli_epi64(sq_m128i_sample, 4)),
    BUSTER_SQ_TYPED(_mm_srli_epi64(sq_m128i_sample, 4)),
    { 0, 0, 0, 0 },
};

// Constant static vector initializers (Clang-compatible folding; GCC rejects as non-constant).
static const SqV2di sq_const_base = { 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL };
const SqV2di sq_init_sll_0 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 0);
const SqV2di sq_init_sll_1 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 1);
const SqV2di sq_init_sll_4 = __builtin_ia32_psllqi128(((SqV2di){ 1, 2 }), 4);
const SqV2di sq_init_sll_31 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 31);
const SqV2di sq_init_sll_32 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 32);
const SqV2di sq_init_sll_33 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 33);
const SqV2di sq_init_sll_63 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 63);
const SqV2di sq_init_sll_64 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 64);
const SqV2di sq_init_sll_65 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 65);
const SqV2di sq_init_sll_255 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 255);
const SqV2di sq_init_sll_256 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), 256);
const SqV2di sq_init_sll_neg1 = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL }), -1);
const SqV2di sq_init_sll_intmin = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, -1LL }), INT_MIN);
const SqV2di sq_init_sll_intmax = __builtin_ia32_psllqi128(((SqV2di){ 0x0123456789abcdefLL, -1LL }), INT_MAX);
const SqV2di sq_init_srl_0 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 0);
const SqV2di sq_init_srl_1 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 1);
const SqV2di sq_init_srl_4 = __builtin_ia32_psrlqi128(((SqV2di){ 16, 32 }), 4);
const SqV2di sq_init_srl_31 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 31);
const SqV2di sq_init_srl_32 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 32);
const SqV2di sq_init_srl_33 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 33);
const SqV2di sq_init_srl_63 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 63);
const SqV2di sq_init_srl_64 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 64);
const SqV2di sq_init_srl_65 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 65);
const SqV2di sq_init_srl_255 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 255);
const SqV2di sq_init_srl_256 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), 256);
const SqV2di sq_init_srl_neg1 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, (long long)0x80000001fedcba98ULL }), -1);
const SqV2di sq_init_srl_intmin = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, 0x7fffffffffffffffLL }), INT_MIN);
const SqV2di sq_init_srl_intmax = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, 0x7fffffffffffffffLL }), INT_MAX);
const SqV2di sq_init_nested = __builtin_ia32_psllqi128(__builtin_ia32_psrlqi128(((SqV2di){ -1LL, 0x0123456789abcdefLL }), 33), 5);
const __m128i sq_init_m128i = (__m128i)__builtin_ia32_psllqi128((__m128i){ 0x0000000300000001LL, (long long)0x800000017fffffffULL }, 32);
const SqV2di sq_init_const_var = __builtin_ia32_psrlqi128(sq_const_base, 3.9);
const SqV2di sq_init_trunc_cnt = __builtin_ia32_psllqi128(((SqV2di){ 1, 2 }), 0x100000002LL);
const SqV2di sq_init_trunc_32 = __builtin_ia32_psllqi128(((SqV2di){ 1, 0x12345678LL }), 0x200000020LL);
const SqV2di sq_init_trunc_64 = __builtin_ia32_psrlqi128(((SqV2di){ -1LL, -2LL }), 0x100000040LL);
const SqV2di sq_init_complex_cnt = __builtin_ia32_psllqi128(((SqV2di){ 3, 5 }), __builtin_complex(4.9, 100.0));
const SqV2di sq_init_vec_arith = __builtin_ia32_psllqi128(((SqV2di){ 1, -2 }) + ((SqV2di){ 3, -4 }), 33);
const SqV2di sq_init_vec_xor = __builtin_ia32_psrlqi128(((SqV2di){ (long long)0x8000000000000000ULL, -1LL }) ^ ((SqV2di){ 1, 4 }), 1);
const SqV2di sq_init_v4sf = __builtin_ia32_psrlqi128((SqV4sf){ 1.5f, -2.25f, 0.0f, 1024.5f }, 36);
const SqV2di sq_init_v4sf_arith = __builtin_ia32_psrlqi128((SqV4sf){ 1.0f, -2.0f, 3.0f, 4.0f } + (SqV4sf){ 0.5f, -0.25f, 0.75f, 0.125f }, 1);
const SqV2di sq_init_v2df = __builtin_ia32_psllqi128((SqV2df){ -3.5, 42.125 }, 3);
const SqV2di sq_init_v16qi = __builtin_ia32_psllqi128((SqV16qi){ 1, 2, 3, -128, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 127 }, 34);
const SqV2di sq_init_v4su = __builtin_ia32_psrlqi128((SqV4su){ 0xf0000001u, 0x00ff00ffu, 0x80000000u, 0x12345678u }, 35);
const SqV2di sq_init_v2du = __builtin_ia32_psrlqi128((SqV2du){ 0xf000000100ff00ffULL, 0x8000000012345678ULL }, 5);
__extension__ typedef unsigned __int128 SqU128;
const SqV2di sq_init_i128 = __builtin_ia32_psllqi128((SqV2di)(((SqU128)0x0123456789abcdefULL << 64) | 0xfedcba9876543210ULL), 1);
const SqV2di sq_init_post_arith = __builtin_ia32_psllqi128(((SqV2di){ 1, 2 }), 33) + ((SqV2di){ 10, 20 });
static const struct
{
    SqV2di v;
} sq_const_box = { { -8LL, 0x123456789abcdef0LL } };
const SqV2di sq_init_const_field = __builtin_ia32_psrlqi128(sq_const_box.v, 32);
static const union
{
    int a;
    SqV2di v;
} sq_const_union = { .v = { 1, (long long)0xf000000000000002ULL } };
const SqV2di sq_init_const_union = __builtin_ia32_psrlqi128(sq_const_union.v, 1);

SqV2di sq_local_static(void)
{
    static const SqV2di a = __builtin_ia32_psllqi128(((SqV2di){ 3, (long long)0x8000000100000005ULL }), 33);
    static const SqV2di b = __builtin_ia32_psrlqi128(((SqV2di){ -5LL, (long long)0x8000000100000005ULL }), 32);
    static const SqV2di c = __builtin_ia32_psllqi128(((SqV2di){ -1LL, 0x7fffffffffffffffLL }), 64);
    return (a ^ b) ^ c;
}

SqV2di sq_repro(SqV2di x, int n)
{
    return __builtin_ia32_psllqi128(__builtin_ia32_psrlqi128(x, n), n);
}

SqV2di sq_builtin_sll(SqV2di a, int c)
{
    return __builtin_ia32_psllqi128(a, c);
}

SqV2di sq_builtin_srl(SqV2di a, int c)
{
    return __builtin_ia32_psrlqi128(a, c);
}

__m128i sq_wrap_sll(__m128i a, int c)
{
    return _mm_slli_epi64(a, c);
}

__m128i sq_wrap_srl(__m128i a, int c)
{
    return _mm_srli_epi64(a, c);
}

__m128i sq_wrap_sll_imm4(__m128i a)
{
    return _mm_slli_epi64(a, 4);
}

__m128i sq_wrap_srl_imm32(__m128i a)
{
    return _mm_srli_epi64(a, 32);
}

__m128i sq_wrap_sll_imm64(__m128i a)
{
    return _mm_slli_epi64(a, 64);
}

__m128i sq_wrap_srl_imm256(__m128i a)
{
    return _mm_srli_epi64(a, 256);
}

__m128i sq_wrap_sll_imm_neg1(__m128i a)
{
    return _mm_slli_epi64(a, -1);
}

void sq_imm_builtin_all(SqV2di a, SqV2di* out)
{
    out[0] = __builtin_ia32_psllqi128(a, 0);
    out[1] = __builtin_ia32_psllqi128(a, 1);
    out[2] = __builtin_ia32_psllqi128(a, 31);
    out[3] = __builtin_ia32_psllqi128(a, 32);
    out[4] = __builtin_ia32_psllqi128(a, 33);
    out[5] = __builtin_ia32_psllqi128(a, 63);
    out[6] = __builtin_ia32_psllqi128(a, 64);
    out[7] = __builtin_ia32_psllqi128(a, 65);
    out[8] = __builtin_ia32_psllqi128(a, 255);
    out[9] = __builtin_ia32_psllqi128(a, 256);
    out[10] = __builtin_ia32_psllqi128(a, -1);

    out[11] = __builtin_ia32_psrlqi128(a, 0);
    out[12] = __builtin_ia32_psrlqi128(a, 1);
    out[13] = __builtin_ia32_psrlqi128(a, 31);
    out[14] = __builtin_ia32_psrlqi128(a, 32);
    out[15] = __builtin_ia32_psrlqi128(a, 33);
    out[16] = __builtin_ia32_psrlqi128(a, 63);
    out[17] = __builtin_ia32_psrlqi128(a, 64);
    out[18] = __builtin_ia32_psrlqi128(a, 65);
    out[19] = __builtin_ia32_psrlqi128(a, 255);
    out[20] = __builtin_ia32_psrlqi128(a, 256);
    out[21] = __builtin_ia32_psrlqi128(a, -1);
}

void sq_imm_wrap_all(__m128i a, __m128i* out)
{
    out[0] = _mm_slli_epi64(a, 0);
    out[1] = _mm_slli_epi64(a, 1);
    out[2] = _mm_slli_epi64(a, 31);
    out[3] = _mm_slli_epi64(a, 32);
    out[4] = _mm_slli_epi64(a, 33);
    out[5] = _mm_slli_epi64(a, 63);
    out[6] = _mm_slli_epi64(a, 64);
    out[7] = _mm_slli_epi64(a, 65);
    out[8] = _mm_slli_epi64(a, 255);
    out[9] = _mm_slli_epi64(a, 256);
    out[10] = _mm_slli_epi64(a, -1);

    out[11] = _mm_srli_epi64(a, 0);
    out[12] = _mm_srli_epi64(a, 1);
    out[13] = _mm_srli_epi64(a, 31);
    out[14] = _mm_srli_epi64(a, 32);
    out[15] = _mm_srli_epi64(a, 33);
    out[16] = _mm_srli_epi64(a, 63);
    out[17] = _mm_srli_epi64(a, 64);
    out[18] = _mm_srli_epi64(a, 65);
    out[19] = _mm_srli_epi64(a, 255);
    out[20] = _mm_srli_epi64(a, 256);
    out[21] = _mm_srli_epi64(a, -1);
}

SqV2di sq_vec_conv(SqV2du u2, __m128i m, SqV4si i4, SqV16qi b16, SqV4sf f4, SqV2df d2, int c)
{
    const SqV2di r0 = __builtin_ia32_psllqi128(u2, c);
    const SqV2di r1 = __builtin_ia32_psrlqi128(m, c);
    const SqV2di r2 = __builtin_ia32_psllqi128(i4, c);
    const SqV2di r3 = __builtin_ia32_psrlqi128(b16, 33);
    const SqV2di r4 = __builtin_ia32_psllqi128(f4, 3);
    const SqV2di r5 = __builtin_ia32_psrlqi128(d2, 5);
    return ((r0 ^ r1) ^ (r2 ^ r3)) ^ (r4 ^ r5);
}

SqV2di sq_count_conv(
    SqV2di a, signed char sc, short ss, unsigned u, long sl, long long sll, unsigned long long ull, _Bool b, unsigned seed, const SqFields* f)
{
    const float fv = (float)((int)(seed & 127u) - 16) + 0.75f;
    const double dv = (double)(seed & 127u) + 0.25;
    SqV2di acc = __builtin_ia32_psllqi128(a, sc);
    acc ^= __builtin_ia32_psrlqi128(a, ss);
    acc ^= __builtin_ia32_psllqi128(a, u);
    acc ^= __builtin_ia32_psrlqi128(a, sl);
    acc ^= __builtin_ia32_psllqi128(a, sll);
    acc ^= __builtin_ia32_psrlqi128(a, ull);
    acc ^= __builtin_ia32_psllqi128(a, b);
    acc ^= __builtin_ia32_psrlqi128(a, fv);
    acc ^= __builtin_ia32_psllqi128(a, dv);
    acc ^= __builtin_ia32_psrlqi128(a, f->u3);
    acc ^= __builtin_ia32_psllqi128(a, f->s5);
    acc ^= __builtin_ia32_psrlqi128(a, f->u9);
    acc ^= __builtin_ia32_psllqi128(a, 0x100000002LL);
    acc ^= __builtin_ia32_psrlqi128(a, 0x100000020LL);
    acc ^= __builtin_ia32_psllqi128(a, 0x100000040LL);
    acc ^= __builtin_ia32_psrlqi128(a, 0x1ffffffffLL);
    return acc;
}

static SqV2di sq_vec_bump(SqV2di* state, unsigned* calls)
{
    *calls += 1u;
    const SqV2di cur = *state;
    const SqV2di step = { 0x1111111101010101LL, 0x0001000100000001LL };
    *state = cur ^ step;
    return cur;
}

static int sq_cnt_bump(int* state, unsigned* calls)
{
    *calls += 1u;
    const int cur = *state;
    *state = (int)((unsigned)cur + 5u);
    return cur;
}

void sq_eval_once(
    SqV2di a, int c, SqV2di* vec_state, int* cnt_state, volatile int* vcnt, unsigned* vec_calls, unsigned* cnt_calls, SqV2di* out)
{
    // Every operand must be evaluated once, including when the shift count is constant and out of range.
    out[0] = __builtin_ia32_psllqi128(sq_vec_bump(vec_state, vec_calls), 64);
    out[1] = __builtin_ia32_psrlqi128(sq_vec_bump(vec_state, vec_calls), 256);
    out[2] = __builtin_ia32_psllqi128(sq_vec_bump(vec_state, vec_calls), -1);
    out[3] = (SqV2di)_mm_slli_epi64((__m128i)sq_vec_bump(vec_state, vec_calls), 255);
    out[4] = (SqV2di)_mm_srli_epi64((__m128i)sq_vec_bump(vec_state, vec_calls), -1);
    out[5] = __builtin_ia32_psllqi128(sq_vec_bump(vec_state, vec_calls), c);
    out[6] = __builtin_ia32_psrlqi128(sq_vec_bump(vec_state, vec_calls), c);
    out[7] = __builtin_ia32_psllqi128(a, sq_cnt_bump(cnt_state, cnt_calls));
    out[8] = __builtin_ia32_psrlqi128(a, sq_cnt_bump(cnt_state, cnt_calls));
    out[9] = (SqV2di)_mm_slli_epi64((__m128i)a, *vcnt);
    out[10] = (SqV2di)_mm_srli_epi64((__m128i)a, *vcnt);
}

unsigned long sq_uneval_once(SqV2di* vec_state, unsigned* calls)
{
    unsigned long sum = 0UL;
    sum += sizeof(__builtin_ia32_psllqi128(sq_vec_bump(vec_state, calls), 4));
    sum += sizeof(__builtin_ia32_psrlqi128(sq_vec_bump(vec_state, calls), -1));
    sum += sizeof(__builtin_ia32_psllqi128(sq_vec_bump(vec_state, calls), 256));
    sum += _Alignof(__typeof__(__builtin_ia32_psrlqi128(sq_vec_bump(vec_state, calls), 64)));
    sum += (unsigned long)_Generic(__builtin_ia32_psllqi128(sq_vec_bump(vec_state, calls), 1), SqV2di: 100u, SqV2l: 1u, default: 0u);
    sum += (unsigned long)_Generic(_mm_srli_epi64((__m128i)sq_vec_bump(vec_state, calls), 4), __m128i: 200u, default: 0u);
    return sum + (unsigned long)*calls;
}

__m128i sq_abi_many(
    __m128i v0, __m128i v1, __m128i v2, __m128i v3, __m128i v4, __m128i v5, __m128i v6, __m128i v7, __m128i v8, __m128i v9, int c)
{
    const __m128i a = _mm_xor_si128(_mm_slli_epi64(v0, c), _mm_srli_epi64(v1, c));
    const __m128i b = _mm_xor_si128(_mm_slli_epi64(v2, 33), _mm_srli_epi64(v3, 32));
    const __m128i d = _mm_xor_si128(_mm_srli_epi64(v4, 63), _mm_slli_epi64(v5, 7));
    const __m128i e = _mm_xor_si128(_mm_slli_epi64(v6, 64), _mm_srli_epi64(v7, 256));
    const __m128i f = _mm_xor_si128(_mm_srli_epi64(v8, -1), _mm_slli_epi64(v9, c));
    return _mm_xor_si128(_mm_xor_si128(a, b), _mm_xor_si128(_mm_xor_si128(d, e), f));
}

SqV2di sq_deep(SqV2di a, SqV2di b, int c0, int c1, int c2)
{
    const SqV2di p0 = __builtin_ia32_psllqi128(a, c0);
    const SqV2di p1 = __builtin_ia32_psrlqi128(b, c1);
    const SqV2di p2 = __builtin_ia32_psllqi128(__builtin_ia32_psrlqi128(a ^ b, c2), c2);
    const SqV2di p3 = (SqV2di)_mm_slli_epi64((__m128i)(p0 ^ p1), 1);
    const SqV2di p4 = (SqV2di)_mm_srli_epi64((__m128i)(p1 ^ p2), 33);
    const long long k = (long long)((((unsigned long long)(unsigned)c0) * 3ULL) ^ (((unsigned long long)(unsigned)c1) * 5ULL) ^
                                    (((unsigned long long)(unsigned)c2) * 7ULL));
    const SqV2di kv = { k, k ^ 0x100000001LL };
    return ((p0 ^ p3) ^ (p1 ^ p4)) ^ (p2 ^ kv);
}
