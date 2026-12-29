// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The operations on vectors from shl.w on (#6125): what each does lane by lane, on which types, for which targets, and what they make of undefined
// bits. Then division, which is made of them. Part of tests/compiler/opt/ir.c.
//
// Both interpreters compute with one function, and that with the host's floating point. So the results here come from integers alone: from
// compiler/number.c (#6274), and for square roots and roundings from this file. They are compared with the processor's instruction too.

#include "vec_division.c"

// What the name of an operation says, without a look at its line in BUSTER_WF_VEC_LIST.
enum WfTestArithKind
{
    WF_TEST_SHIFT,
    WF_TEST_RESIZE, // integers to wider or narrower ones
    WF_TEST_FROM_INT,
    WF_TEST_TO_INT,
    WF_TEST_REAL, // float to double, and back
    WF_TEST_LESSER, // minimum and maximum
    WF_TEST_FUSED,
    WF_TEST_ROOT,
    WF_TEST_ROUND,
    WF_TEST_PERM,
    WF_TEST_PERM2,
    WF_TEST_JOIN,
    WF_TEST_QUARTER,
    WF_TEST_MULHI,
};

typedef struct WfTestArith WfTestArith;
struct WfTestArith
{
    uint32_t what;
    enum WfTestArithKind kind;
    uint32_t from; // the bytes of an operand's lane
    uint32_t to;   // and of a result's
    bool with_sign;
    bool real; // operands in floating point
    bool other; // a shift to the right, a maximum
    bool minus_product;
    bool minus_third;
};

static WfTestArith wf_test_arith_of(uint32_t what)
{
    const char* const name = wf_ir_vec_names[what];
    const char* const dot = strchr(name, '.');
    const char* const rest = dot != NULL ? dot + 1 : "";
    const size_t first = dot != NULL ? (size_t)(dot - name) : strlen(name);
    const uint32_t bytes = rest[0] == 'i' || rest[0] == 'u' || rest[0] == 'f' ? (uint32_t)strtoul(rest + 1, NULL, 10) / 8u : wf_test_letter_bytes(rest[0]);
    WfTestArith t = { .what = what, .from = bytes, .to = bytes, .with_sign = rest[0] == 'i', .real = rest[0] == 'f' };
    if (strncmp(name, "sh", 2u) == 0 || strncmp(name, "sar", 3u) == 0)
    {
        t.kind = WF_TEST_SHIFT;
        t.with_sign = name[1] == 'a';
        t.other = name[2] == 'r';
    }
    else if (first >= 4u && strncmp(name + first - 3u, "ext", 3u) == 0)
    {
        t.kind = WF_TEST_RESIZE;
        t.to = wf_test_letter_bytes(rest[1]);
        t.with_sign = name[0] == 's';
    }
    else if (strncmp(name, "trunc", 5u) == 0)
    {
        t.kind = WF_TEST_RESIZE;
        t.to = wf_test_letter_bytes(rest[1]);
    }
    else if (strncmp(name, "cvt", 3u) == 0)
    {
        const char* const second = strchr(rest, '.') + 1;
        t.to = (uint32_t)strtoul(second + 1, NULL, 10) / 8u;
        t.kind = second[0] != 'f' ? WF_TEST_TO_INT : t.real ? WF_TEST_REAL : WF_TEST_FROM_INT;
        t.with_sign = second[0] != 'f' ? second[0] == 'i' : t.with_sign;
    }
    else if (strncmp(name, "min", 3u) == 0 || strncmp(name, "max", 3u) == 0)
    {
        t.kind = WF_TEST_LESSER;
        t.other = name[1] == 'a';
    }
    else if (first >= 4u && (strncmp(name + first - 4u, "madd", 4u) == 0 || strncmp(name + first - 4u, "msub", 4u) == 0))
    {
        t.kind = WF_TEST_FUSED;
        t.minus_product = name[0] == 'n';
        t.minus_third = name[first - 1u] == 'b';
    }
    else if (strncmp(name, "sqrt", 4u) == 0)
    {
        t.kind = WF_TEST_ROOT;
    }
    else if (strncmp(name, "round", 5u) == 0)
    {
        t.kind = WF_TEST_ROUND;
    }
    else if (strncmp(name, "perm", 4u) == 0)
    {
        t.kind = first == 4u ? WF_TEST_PERM : WF_TEST_PERM2;
    }
    else if (strncmp(name, "pmulh", 5u) == 0)
    {
        t.kind = WF_TEST_MULHI;
        t.from = 2u;
        t.to = 2u;
        t.with_sign = name[5] == 'w';
    }
    else
    {
        t.kind = strcmp(name, "join") == 0 ? WF_TEST_JOIN : WF_TEST_QUARTER;
        t.from = 1u;
        t.to = 1u;
    }
    return t;
}

// The bytes of the operands and of the result where the longest has 16, 32 or 64. False if no instruction does that.
static bool wf_test_arith_form(const WfTestArith* t, uint32_t longest, uint32_t* from, uint32_t* width)
{
    const uint32_t larger = t->from > t->to ? t->from : t->to;
    const uint32_t shorter = longest / larger * (t->from < t->to ? t->from : t->to);
    bool there = true;
    *from = longest;
    *width = longest;
    if (t->kind == WF_TEST_JOIN)
    {
        *from = longest / 2u;
        there = longest > 16u;
    }
    else if (t->kind == WF_TEST_QUARTER)
    {
        *width = 16u;
        there = longest == 64u;
    }
    else if (t->kind == WF_TEST_PERM)
    {
        there = longest > 16u || t->to < 4u;
    }
    else if (t->from != t->to)
    {
        *(t->from < t->to ? from : width) = shorter < 16u ? 16u : shorter;
    }
    return there;
}

static uint32_t wf_test_arith_operands(const WfTestArith* t)
{
    const bool three = t->kind == WF_TEST_FUSED || t->kind == WF_TEST_PERM2;
    const bool two = t->kind == WF_TEST_SHIFT || t->kind == WF_TEST_LESSER || t->kind == WF_TEST_PERM || t->kind == WF_TEST_JOIN || t->kind == WF_TEST_MULHI;
    return three ? 3u : two ? 2u : 1u;
}

// ---------------------------------------------------------------------------
// Lanes in integer code
// ---------------------------------------------------------------------------

static uint64_t wf_test_ones(uint32_t bytes)
{
    return UINT64_MAX >> (64u - 8u * bytes);
}

static uint64_t wf_test_sign(uint32_t bytes)
{
    return UINT64_C(1) << (8u * bytes - 1u);
}

static uint64_t wf_test_infinity(uint32_t bytes)
{
    return bytes == 4u ? UINT64_C(0x7F800000) : UINT64_C(0x7FF0000000000000);
}

static uint64_t wf_test_quiet(uint32_t bytes)
{
    return bytes == 4u ? UINT64_C(0x400000) : UINT64_C(0x8000000000000);
}

static bool wf_test_is_nan(uint32_t bytes, uint64_t v)
{
    return (v & ~wf_test_sign(bytes)) > wf_test_infinity(bytes);
}

// What an x86 processor gives for an operation without a result.
static uint64_t wf_test_no_number(uint32_t bytes)
{
    return wf_test_sign(bytes) | wf_test_infinity(bytes) | wf_test_quiet(bytes);
}

static WfRealFormat wf_test_format(uint32_t bytes)
{
    return bytes == 4u ? WF_REAL_F32 : WF_REAL_F64;
}

static WfReal wf_test_real(uint32_t bytes, uint64_t v)
{
    return wf_real_from_bits(wf_test_format(bytes), v);
}

static uint64_t wf_test_real_bits(uint32_t bytes, WfReal r)
{
    return (uint64_t)wf_real_bits(wf_test_format(bytes), r);
}

// The value or the undefined bits V of a lane, shifted by COUNT.
static uint64_t wf_test_shift(const WfTestArith* t, uint64_t v, uint64_t count)
{
    const uint32_t bits = 8u * t->to;
    uint64_t r = 0u;
    for (uint32_t k = 0u; k < bits; k += 1u)
    {
        const uint64_t at = !t->other ? (uint64_t)k - count : k + (count < bits ? count : bits); // of the bit that comes to K
        const uint64_t taken = t->with_sign && at >= bits ? bits - 1u : at;
        r |= taken < bits && !(!t->other && count > k) ? ((v >> taken) & 1u) << k : 0u;
    }
    return r;
}

// The same as an integer of another size.
static uint64_t wf_test_resize(const WfTestArith* t, uint64_t v)
{
    const uint32_t bits = 8u * t->from;
    uint64_t r = 0u;
    for (uint32_t k = 0u; k < 8u * t->to; k += 1u)
    {
        r |= k < bits ? ((v >> k) & 1u) << k : t->with_sign ? ((v >> (bits - 1u)) & 1u) << k : 0u;
    }
    return r;
}

// V taken apart: its significand times 2 to the power *POWER, without its sign.
static uint64_t wf_test_significand(uint32_t bytes, uint64_t v, int32_t* power)
{
    const uint32_t digits = bytes == 4u ? 23u : 52u;
    const uint64_t field = (v & ~wf_test_sign(bytes)) >> digits;
    const uint64_t fraction = v & ((UINT64_C(1) << digits) - 1u);
    *power = (int32_t)(field == 0u ? 1u : field) - (bytes == 4u ? 127 : 1023) - (int32_t)digits;
    return fraction | (field == 0u ? 0u : UINT64_C(1) << digits);
}

// The square root of V, which is no NaN. The significand gets as many zeros below as make the root longer than any format, and an even power.
static uint64_t wf_test_root(uint32_t bytes, uint64_t v)
{
    uint64_t r = v; // of 0, -0 and infinity
    if ((v & ~wf_test_sign(bytes)) != 0u && (v & wf_test_sign(bytes)) != 0u)
    {
        r = wf_test_no_number(bytes);
    }
    else if (v != 0u && v != wf_test_sign(bytes) && v != wf_test_infinity(bytes))
    {
        int32_t power = 0;
        const uint64_t significand = wf_test_significand(bytes, v, &power);
        int32_t up = 126 - (63 - __builtin_clzll(significand));
        up -= (power - up) & 1;
        const unsigned __int128 square = (unsigned __int128)significand << up;
        uint64_t root = 0u;
        for (uint32_t k = 64u; k > 0u; k -= 1u)
        {
            const uint64_t more = root | (UINT64_C(1) << (k - 1u));
            root = (unsigned __int128)more * more <= square ? more : root;
        }
        const bool rest = (unsigned __int128)root * root != square;
        r = wf_test_real_bits(bytes, wf_soft_pack(wf_test_format(bytes), wf_soft_from_integer(root, (power - up) / 2, rest)));
    }
    return r;
}

// V, which is no NaN, as a whole number: MODE 0 to nearest, ties to even, 1 down, 2 up, 3 towards 0. It keeps its sign, also as a zero.
static uint64_t wf_test_whole(uint32_t bytes, uint32_t mode, uint64_t v)
{
    const uint64_t sign = v & wf_test_sign(bytes);
    int32_t power = 0;
    const uint64_t significand = wf_test_significand(bytes, v, &power);
    uint64_t r = v;
    if (power < 0)
    {
        const uint32_t down = (uint32_t)-power;
        const uint64_t whole = down < 64u ? significand >> down : 0u;
        const uint64_t rest = down < 64u ? significand & ((UINT64_C(1) << down) - 1u) : significand;
        const uint64_t half = down <= 64u ? UINT64_C(1) << (down - 1u) : UINT64_MAX;
        const bool nearest = rest > half || (rest == half && (whole & 1u) != 0u);
        const bool more = mode == 0u ? nearest : mode == 1u ? sign != 0u && rest != 0u : mode == 2u && sign == 0u && rest != 0u;
        r = sign | wf_test_real_bits(bytes, wf_real_from_int(wf_test_format(bytes), (__int128)(whole + (more ? 1u : 0u)), true));
    }
    return r;
}

// What lanes A, B and C give. *ANY has the bits that the processor decides about: those of a NaN if several come in.
static uint64_t wf_test_arith_lane(const WfTestArith* t, uint32_t imm, uint64_t a, uint64_t b, uint64_t c, uint64_t* any)
{
    const uint32_t from = t->from;
    const uint32_t to = t->to;
    uint64_t r = 0u;
    *any = 0u;
    if (t->kind == WF_TEST_SHIFT)
    {
        r = wf_test_shift(t, a, b);
    }
    else if (t->kind == WF_TEST_RESIZE)
    {
        r = wf_test_resize(t, a);
    }
    else if (t->kind == WF_TEST_MULHI)
    {
        const uint32_t prod = t->with_sign ? (uint32_t)((int32_t)(int16_t)a * (int32_t)(int16_t)b) : (uint32_t)(uint16_t)a * (uint32_t)(uint16_t)b;
        r = (uint64_t)(prod >> 16);
    }
    else if (t->kind == WF_TEST_LESSER)
    {
        const uint64_t flip = t->with_sign ? wf_test_sign(to) : 0u;
        const WfRealOrder order = t->real                  ? wf_real_compare(wf_test_format(to), wf_test_real(to, a), wf_test_real(to, b))
                                  : (a ^ flip) < (b ^ flip) ? WF_REAL_LESS
                                  : a == b                  ? WF_REAL_EQUAL
                                                            : WF_REAL_GREATER;
        r = order == (t->other ? WF_REAL_GREATER : WF_REAL_LESS) ? a : b;
    }
    else if (t->kind == WF_TEST_FROM_INT)
    {
        const __int128 value = t->with_sign && (a & wf_test_sign(from)) != 0u ? (__int128)a - ((__int128)1 << (8u * from)) : (__int128)a;
        r = wf_test_real_bits(to, wf_real_from_int(wf_test_format(to), value, !t->with_sign));
    }
    else if (t->kind == WF_TEST_TO_INT)
    {
        __int128 value = 0;
        const bool fits = wf_real_to_int(wf_test_format(from), wf_test_real(from, a), 8u * to, !t->with_sign, &value);
        r = fits ? (uint64_t)value & wf_test_ones(to) : t->with_sign ? wf_test_sign(to) : wf_test_ones(to);
    }
    else if (t->kind == WF_TEST_FUSED && (wf_test_is_nan(to, a) || wf_test_is_nan(to, b) || wf_test_is_nan(to, c)))
    {
        const uint32_t nans = (wf_test_is_nan(to, a) ? 1u : 0u) + (wf_test_is_nan(to, b) ? 1u : 0u) + (wf_test_is_nan(to, c) ? 1u : 0u);
        r = (wf_test_is_nan(to, a) ? a : wf_test_is_nan(to, b) ? b : c) | wf_test_quiet(to);
        *any = nans > 1u ? wf_test_sign(to) | (wf_test_quiet(to) - 1u) : 0u;
    }
    else if (t->kind == WF_TEST_FUSED)
    {
        const uint64_t first = t->minus_product ? a ^ wf_test_sign(to) : a;
        const uint64_t third = t->minus_third ? c ^ wf_test_sign(to) : c;
        r = wf_test_real_bits(to, wf_real_fma(wf_test_format(to), wf_test_real(to, first), wf_test_real(to, b), wf_test_real(to, third)));
        r = wf_test_is_nan(to, r) ? wf_test_no_number(to) : r;
    }
    else if (t->kind == WF_TEST_REAL && wf_test_is_nan(from, a))
    {
        // The upper bits of what it carries stay.
        const uint64_t carried = a & (wf_test_quiet(from) - 1u);
        r = ((a & wf_test_sign(from)) != 0u ? wf_test_sign(to) : 0u) | wf_test_infinity(to) | wf_test_quiet(to) | (from == 4u ? carried << 29 : carried >> 29);
    }
    else if (t->kind == WF_TEST_REAL)
    {
        r = wf_test_real_bits(to, wf_real_convert(wf_test_format(from), wf_test_format(to), wf_test_real(from, a)));
    }
    else if (wf_test_is_nan(to, a))
    {
        r = a | wf_test_quiet(to);
    }
    else
    {
        r = t->kind == WF_TEST_ROOT ? wf_test_root(to, a) : wf_test_whole(to, imm & 3u, a);
    }
    return r;
}

// The fused instructions themselves. Their intrinsics are a negation and vfmadd in a build without optimization, and that negates a NaN too.
#define BUSTER_WF_TEST_FUSED(name, instruction)                                           \
    static __m128i wf_test_host_##name(__m128i a, __m128i b, __m128i c)                   \
    {                                                                                     \
        __asm__(instruction " %2, %1, %0" : "+x"(a) : "x"(b), "x"(c));                    \
        return a;                                                                         \
    }
BUSTER_WF_TEST_FUSED(madd_f32, "vfmadd213ss")
BUSTER_WF_TEST_FUSED(madd_f64, "vfmadd213sd")
BUSTER_WF_TEST_FUSED(msub_f32, "vfmsub213ss")
BUSTER_WF_TEST_FUSED(msub_f64, "vfmsub213sd")
BUSTER_WF_TEST_FUSED(nmadd_f32, "vfnmadd213ss")
BUSTER_WF_TEST_FUSED(nmadd_f64, "vfnmadd213sd")
BUSTER_WF_TEST_FUSED(nmsub_f32, "vfnmsub213ss")
BUSTER_WF_TEST_FUSED(nmsub_f64, "vfnmsub213sd")
#undef BUSTER_WF_TEST_FUSED

static bool wf_test_arith_host_has(const WfTestArith* t)
{
    const bool avx512 = __builtin_cpu_supports("avx512dq") != 0 && __builtin_cpu_supports("avx512vl") != 0;
    const bool only_512 = t->what == WF_VEC_CVTU64F32 || t->what == WF_VEC_CVTU64F64 || t->what == WF_VEC_CVTF32U32 ||
                          t->what == WF_VEC_CVTF32U64 || t->what == WF_VEC_CVTF64U32 || t->what == WF_VEC_CVTF64U64;
    return avx512 || !only_512;
}

__attribute__((target("avx512dq,avx512vl")))
static __m128i wf_test_arith_host_avx512(const WfTestArith* t, uint32_t imm, __m128i x, __m128 fx, __m128d dx)
{
    __m128i r = _mm_setzero_si128();
    switch (t->what)
    {
        case WF_VEC_CVTU32F32: r = _mm_castps_si128(_mm_cvtepu32_ps(x)); break;
        case WF_VEC_CVTI64F32: r = _mm_castps_si128(_mm_cvtepi64_ps(x)); break;
        case WF_VEC_CVTU64F32: r = _mm_castps_si128(_mm_cvtepu64_ps(x)); break;
        case WF_VEC_CVTU32F64: r = _mm_castpd_si128(_mm_cvtepu32_pd(x)); break;
        case WF_VEC_CVTI64F64: r = _mm_castpd_si128(_mm_cvtepi64_pd(x)); break;
        case WF_VEC_CVTU64F64: r = _mm_castpd_si128(_mm_cvtepu64_pd(x)); break;
        case WF_VEC_CVTF32U32: r = _mm_cvttps_epu32(fx); break;
        case WF_VEC_CVTF32I64: r = _mm_cvttps_epi64(fx); break;
        case WF_VEC_CVTF32U64: r = _mm_cvttps_epu64(fx); break;
        case WF_VEC_CVTF64U32: r = _mm_cvttpd_epu32(dx); break;
        case WF_VEC_CVTF64I64: r = _mm_cvttpd_epi64(dx); break;
        case WF_VEC_CVTF64U64: r = _mm_cvttpd_epu64(dx); break;
        case WF_VEC_ROUNDF32:
            r = _mm_castps_si128(imm == 8u ? _mm_roundscale_ps(fx, 8) : imm == 9u ? _mm_roundscale_ps(fx, 9) : imm == 10u ? _mm_roundscale_ps(fx, 10) : _mm_roundscale_ps(fx, 11));
            break;
        case WF_VEC_ROUNDF64:
            r = _mm_castpd_si128(imm == 8u ? _mm_roundscale_pd(dx, 8) : imm == 9u ? _mm_roundscale_pd(dx, 9) : imm == 10u ? _mm_roundscale_pd(dx, 10) : _mm_roundscale_pd(dx, 11));
            break;
        default: break;
    }
    return r;
}

// The lowest lane of the instruction itself, for floating point.
static uint64_t wf_test_arith_host(const WfTestArith* t, uint32_t imm, uint64_t a, uint64_t b, uint64_t c)
{
    const __m128i x = _mm_cvtsi64_si128((int64_t)a);
    const __m128i y = _mm_cvtsi64_si128((int64_t)b);
    const __m128i z = _mm_cvtsi64_si128((int64_t)c);
    const __m128 fx = _mm_castsi128_ps(x);
    const __m128d dx = _mm_castsi128_pd(x);
    const __m128 fy = _mm_castsi128_ps(y);
    const __m128d dy = _mm_castsi128_pd(y);
    const bool avx512 = __builtin_cpu_supports("avx512dq") != 0 && __builtin_cpu_supports("avx512vl") != 0;
    __m128i r = _mm_setzero_si128();
    switch (t->what)
    {
        case WF_VEC_CVTI32F32: r = _mm_castps_si128(_mm_cvtepi32_ps(x)); break;
        case WF_VEC_CVTU32F32: r = avx512 ? wf_test_arith_host_avx512(t, imm, x, fx, dx) : _mm_castps_si128(_mm_cvtsi64_ss(_mm_setzero_ps(), (int64_t)(uint32_t)a)); break;
        case WF_VEC_CVTI64F32: r = avx512 ? wf_test_arith_host_avx512(t, imm, x, fx, dx) : _mm_castps_si128(_mm_cvtsi64_ss(_mm_setzero_ps(), (int64_t)a)); break;
        case WF_VEC_CVTU64F32: r = wf_test_arith_host_avx512(t, imm, x, fx, dx); break;
        case WF_VEC_CVTI32F64: r = _mm_castpd_si128(_mm_cvtepi32_pd(x)); break;
        case WF_VEC_CVTU32F64: r = avx512 ? wf_test_arith_host_avx512(t, imm, x, fx, dx) : _mm_castpd_si128(_mm_cvtsi64_sd(_mm_setzero_pd(), (int64_t)(uint32_t)a)); break;
        case WF_VEC_CVTI64F64: r = avx512 ? wf_test_arith_host_avx512(t, imm, x, fx, dx) : _mm_castpd_si128(_mm_cvtsi64_sd(_mm_setzero_pd(), (int64_t)a)); break;
        case WF_VEC_CVTU64F64: r = wf_test_arith_host_avx512(t, imm, x, fx, dx); break;
        case WF_VEC_CVTF32I32: r = _mm_cvttps_epi32(fx); break;
        case WF_VEC_CVTF32U32: r = wf_test_arith_host_avx512(t, imm, x, fx, dx); break;
        case WF_VEC_CVTF32I64: r = avx512 ? wf_test_arith_host_avx512(t, imm, x, fx, dx) : _mm_cvtsi64_si128(_mm_cvttss_si64(fx)); break;
        case WF_VEC_CVTF32U64: r = wf_test_arith_host_avx512(t, imm, x, fx, dx); break;
        case WF_VEC_CVTF64I32: r = _mm_cvttpd_epi32(dx); break;
        case WF_VEC_CVTF64U32: r = wf_test_arith_host_avx512(t, imm, x, fx, dx); break;
        case WF_VEC_CVTF64I64: r = avx512 ? wf_test_arith_host_avx512(t, imm, x, fx, dx) : _mm_cvtsi64_si128(_mm_cvttsd_si64(dx)); break;
        case WF_VEC_CVTF64U64: r = wf_test_arith_host_avx512(t, imm, x, fx, dx); break;
        case WF_VEC_CVTF32F64: r = _mm_castpd_si128(_mm_cvtps_pd(fx)); break;
        case WF_VEC_CVTF64F32: r = _mm_castps_si128(_mm_cvtpd_ps(dx)); break;
        case WF_VEC_MINF32: r = _mm_castps_si128(_mm_min_ps(fx, fy)); break;
        case WF_VEC_MINF64: r = _mm_castpd_si128(_mm_min_pd(dx, dy)); break;
        case WF_VEC_MAXF32: r = _mm_castps_si128(_mm_max_ps(fx, fy)); break;
        case WF_VEC_MAXF64: r = _mm_castpd_si128(_mm_max_pd(dx, dy)); break;
        case WF_VEC_MADDF32: r = wf_test_host_madd_f32(x, y, z); break;
        case WF_VEC_MADDF64: r = wf_test_host_madd_f64(x, y, z); break;
        case WF_VEC_MSUBF32: r = wf_test_host_msub_f32(x, y, z); break;
        case WF_VEC_MSUBF64: r = wf_test_host_msub_f64(x, y, z); break;
        case WF_VEC_NMADDF32: r = wf_test_host_nmadd_f32(x, y, z); break;
        case WF_VEC_NMADDF64: r = wf_test_host_nmadd_f64(x, y, z); break;
        case WF_VEC_NMSUBF32: r = wf_test_host_nmsub_f32(x, y, z); break;
        case WF_VEC_NMSUBF64: r = wf_test_host_nmsub_f64(x, y, z); break;
        case WF_VEC_SQRTF32: r = _mm_castps_si128(_mm_sqrt_ps(fx)); break;
        case WF_VEC_SQRTF64: r = _mm_castpd_si128(_mm_sqrt_pd(dx)); break;
        case WF_VEC_ROUNDF32:
            r = avx512 ? wf_test_arith_host_avx512(t, imm, x, fx, dx)
                       : _mm_castps_si128(imm == 8u ? _mm_round_ps(fx, 8) : imm == 9u ? _mm_round_ps(fx, 9) : imm == 10u ? _mm_round_ps(fx, 10) : _mm_round_ps(fx, 11));
            break;
        case WF_VEC_ROUNDF64:
            r = avx512 ? wf_test_arith_host_avx512(t, imm, x, fx, dx)
                       : _mm_castpd_si128(imm == 8u ? _mm_round_pd(dx, 8) : imm == 9u ? _mm_round_pd(dx, 9) : imm == 10u ? _mm_round_pd(dx, 10) : _mm_round_pd(dx, 11));
            break;
        case WF_VEC_PMULHW: r = _mm_mulhi_epi16(x, y); break;
        case WF_VEC_PMULHUW: r = _mm_mulhi_epu16(x, y); break;
        default: break;
    }
    return (uint64_t)_mm_cvtsi128_si64(r) & wf_test_ones(t->to);
}

// ---------------------------------------------------------------------------
// Vectors
// ---------------------------------------------------------------------------

static uint64_t wf_test_lane_at(const uint8_t* v, uint32_t i, uint32_t bytes)
{
    uint64_t r = 0u;
    for (uint32_t k = 0u; k < bytes; k += 1u)
    {
        r |= (uint64_t)v[i * bytes + k] << (8u * k);
    }
    return r;
}

static void wf_test_put_lane(uint8_t* v, uint32_t i, uint32_t bytes, uint64_t value)
{
    for (uint32_t k = 0u; k < bytes; k += 1u)
    {
        v[i * bytes + k] = (uint8_t)(value >> (8u * k));
    }
}

// How often something came up that a test without it wouldn't be worth much.
typedef struct WfTestArithCounts WfTestArithCounts;
struct WfTestArithCounts
{
    uint32_t vectors;
    uint32_t lanes;   // compared with the processor
    uint32_t unfit;   // conversions to integers that can't hold the number
    uint32_t several; // fused operations with more than one NaN
    uint32_t nothing; // operations without a result, such as infinity times 0
    uint32_t cancels; // fused operations whose result is less than a quarter of their third operand
    uint32_t moved;   // undefined elements that a permute takes to another lane
};

// OUT[0] is what the operands IN give, each followed by its undefined bits, and OUT[1] its undefined bits. A lane's result is compared with the
// processor's: false if they differ.
static bool wf_test_arith_expect(const WfTestArith* t, uint32_t imm, uint32_t from, uint32_t width, uint8_t (*in)[64], uint8_t (*out)[64], WfTestArithCounts* counts)
{
    const uint32_t lanes = t->kind == WF_TEST_QUARTER ? 16u : t->from >= t->to ? from / t->from : width / t->to;
    const uint64_t ones = wf_test_ones(t->to);
    bool ok = true;
    memset(out[0], 0, 64u);
    memset(out[1], 0, 64u);
    if (t->kind == WF_TEST_JOIN)
    {
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            memcpy(out[k], in[k], from);
            memcpy(out[k] + from, in[2u + k], from);
        }
    }
    for (uint32_t i = 0u; i < lanes && t->kind != WF_TEST_JOIN; i += 1u)
    {
        uint64_t x[6];
        uint64_t r = 0u;
        uint64_t lost = 0u;
        for (uint32_t k = 0u; k < 6u; k += 1u)
        {
            x[k] = wf_test_lane_at(in[k], i, t->from);
        }
        if (t->kind == WF_TEST_QUARTER)
        {
            r = in[0][16u * imm + i];
            lost = in[1][16u * imm + i];
        }
        else if (t->kind == WF_TEST_PERM || t->kind == WF_TEST_PERM2)
        {
            // All elements in a row, those of two tables one table after the other, and as many low bits of an index as number them.
            const bool two = t->kind == WF_TEST_PERM2;
            const uint64_t reads = (two ? 2u : 1u) * lanes - 1u;
            const uint32_t takes = (uint32_t)(x[two ? 2 : 0] & reads);
            const uint32_t table = !two ? 2u : takes / lanes * 4u;
            r = wf_test_lane_at(in[table], takes % lanes, t->to);
            lost = wf_test_lane_at(in[table + 1u], takes % lanes, t->to);
            counts->moved += lost != 0u && takes % lanes != i ? 1u : 0u;
            lost = (x[two ? 3 : 1] & reads) != 0u ? ones : lost;
        }
        else
        {
            r = wf_test_arith_lane(t, imm, x[0], x[2], x[4], &lost);
            const bool number = (t->real || t->kind == WF_TEST_FROM_INT || t->kind == WF_TEST_MULHI) && wf_test_arith_host_has(t);
            if (number && ((wf_test_arith_host(t, imm, x[0], x[2], x[4]) ^ r) & ~lost) != 0u)
            {
                fprintf(stderr, "FAIL [arithmetic]: %s imm %u of 0x%llx, 0x%llx and 0x%llx is 0x%llx by integers and 0x%llx by the processor\n", wf_ir_vec_names[t->what], imm, (unsigned long long)x[0],
                        (unsigned long long)x[2], (unsigned long long)x[4], (unsigned long long)r, (unsigned long long)wf_test_arith_host(t, imm, x[0], x[2], x[4]));
                ok = false;
            }
            const uint64_t size = ~wf_test_sign(t->to) & ones;
            counts->lanes += number ? 1u : 0u;
            counts->unfit += t->kind == WF_TEST_TO_INT && r == (t->with_sign ? wf_test_sign(t->to) : ones) ? 1u : 0u;
            counts->several += lost != 0u ? 1u : 0u;
            counts->nothing += t->kind == WF_TEST_FUSED && r == wf_test_no_number(t->to) && !wf_test_is_nan(t->to, x[0]) && !wf_test_is_nan(t->to, x[2]) && !wf_test_is_nan(t->to, x[4]) ? 1u : 0u;
            counts->cancels += t->kind == WF_TEST_FUSED && (r & size) != 0u && (r & size) + (wf_test_quiet(t->to) << 3) < (x[4] & size) ? 1u : 0u;
            const bool moves = t->kind == WF_TEST_SHIFT || t->kind == WF_TEST_RESIZE;
            const uint64_t along = t->kind == WF_TEST_SHIFT ? wf_test_shift(t, x[1], x[2]) : wf_test_resize(t, x[1]);
            lost |= moves ? along : 0u;
            lost = (moves ? x[3] : x[1] | x[3] | x[5]) != 0u ? ones : lost;
        }
        wf_test_put_lane(out[0], i, t->to, r);
        wf_test_put_lane(out[1], i, t->to, lost);
    }
    return ok;
}

// A lane for operand K: numbers at the edges of what the operation tells apart, others near them, and any bits.
static uint64_t wf_test_arith_input(const WfTestArith* t, uint32_t k, uint64_t* seed)
{
    const uint32_t bytes = t->from;
    const uint64_t r = wf_test_next(seed);
    const uint64_t s = wf_test_next(seed);
    const uint64_t ones = wf_test_ones(bytes);
    uint64_t v = s;
    if (t->real)
    {
        const uint64_t infinity = wf_test_infinity(bytes);
        const uint64_t least = wf_test_quiet(bytes) << 1; // the least normal number
        const uint64_t edges[] = { 0u, 1u, least - 1u, least, least + 1u, infinity - 1u, infinity, infinity | 1u, infinity | (s & (wf_test_quiet(bytes) - 1u)) | 2u, infinity | wf_test_quiet(bytes),
                                   infinity | wf_test_quiet(bytes) | (s & (wf_test_quiet(bytes) - 1u)) };
        const uint32_t kind = (uint32_t)r & 15u;
        if (kind < 3u)
        {
            v = edges[(r >> 8) % (sizeof(edges) / sizeof(edges[0]))];
        }
        else if (kind < 9u)
        {
            // A quarter of a whole number that lies near a power of two: halves, and the limits of the integers.
            const unsigned __int128 near = ((unsigned __int128)4u << ((r >> 8) % 66u)) + 8u - ((r >> 16) & 15u);
            v = wf_test_real_bits(bytes, wf_soft_pack(wf_test_format(bytes), wf_soft_from_integer(near, -2, false)));
            v += (r >> 24) % 3u - 1u; // and the numbers next to that
        }
        else if (kind < 13u)
        {
            const uint32_t digits = bytes == 4u ? 23u : 52u;
            v = ((uint64_t)((bytes == 4u ? 127u : 1023u) - 30u + (r >> 8) % 100u) << digits) | (s & ((r >> 20) & 1u ? wf_test_ones(1u) << (digits - 8u) : (UINT64_C(1) << digits) - 1u));
        }
        v = (v & ~wf_test_sign(bytes)) | (((r >> 40) & 3u) == 0u ? wf_test_sign(bytes) : 0u);
        v = kind >= 13u ? s : v;
    }
    else if (t->kind == WF_TEST_SHIFT && k == 1u)
    {
        v = (r & 7u) == 0u ? s : (r >> 8) % (8u * bytes + 3u);
    }
    else if ((r & 1u) == 0u)
    {
        v = (UINT64_C(1) << ((r >> 8) % (8u * bytes))) + 2u - ((r >> 16) & 3u); // near a power of two
        v = ((r >> 24) & 1u) != 0u ? ~v : v;
    }
    return v & ones;
}

// Both interpreters' arithmetic on random operands, with some undefined bits, against the integer code.
static bool wf_test_arith_random(WfTestArithCounts* counts)
{
    uint64_t seed = UINT64_C(0xA0761D6478BD642F);
    bool ok = true;
    for (uint32_t n = 0u; n < (WF_VEC_COUNT - WF_VEC_SHLW) * 6000u && ok; n += 1u)
    {
        const WfTestArith t = wf_test_arith_of(WF_VEC_SHLW + n / 6000u);
        uint32_t from = 0u;
        uint32_t width = 0u;
        if (!wf_test_arith_form(&t, 16u << (n / 2000u % 3u), &from, &width))
        {
            continue;
        }
        const uint32_t imm = t.kind == WF_TEST_ROUND ? 8u + (n & 3u) : t.kind == WF_TEST_QUARTER ? n & 3u : 0u;
        uint8_t in[6][64] = { 0 };
        uint8_t want[2][64];
        uint8_t got[2][64];
        for (uint32_t i = 0u; i < wf_test_arith_operands(&t) * from / t.from; i += 1u)
        {
            const uint32_t k = i / (from / t.from);
            const uint32_t at = i % (from / t.from);
            const uint64_t r = wf_test_next(&seed);
            uint64_t v = wf_test_arith_input(&t, k, &seed);
            if (t.kind == WF_TEST_FUSED && k == 2u && (r & 3u) == 0u)
            {
                // Near the product, so that little or nothing is left, for either sign of it.
                const WfReal product = wf_real_binary(wf_test_format(t.from), WF_REAL_MUL, wf_test_real(t.from, wf_test_lane_at(in[0], at, t.from)), wf_test_real(t.from, wf_test_lane_at(in[2], at, t.from)));
                v = (wf_test_real_bits(t.from, product) ^ (t.minus_product == t.minus_third ? wf_test_sign(t.from) : 0u)) + ((r >> 8) & 3u) / 2u;
            }
            wf_test_put_lane(in[2u * k], at, t.from, v);
            wf_test_put_lane(in[2u * k + 1u], at, t.from, ((r >> 16) & 31u) == 0u ? UINT64_C(1) << ((r >> 24) % (8u * t.from)) : 0u);
        }
        ok = wf_test_arith_expect(&t, imm, from, width, in, want, counts);
        wf_interp_vec_bytes(wf_ir_vec_pack(t.what, imm), from, width, in, got);
        for (uint32_t k = 0u; k < 64u; k += 1u)
        {
            got[0][k] = (uint8_t)(got[0][k] & ~want[1][k]);
            want[0][k] = (uint8_t)(want[0][k] & ~want[1][k]);
        }
        if (memcmp(got, want, sizeof(got)) != 0)
        {
            fprintf(stderr, "FAIL [arithmetic]: %s imm %u from %u to %u bytes: a lane differs from the one in integer code, in its %s\n", wf_ir_vec_names[t.what], imm, from, width,
                    memcmp(got[1], want[1], 64u) != 0 ? "undefined bits" : "value");
            ok = false;
        }
        counts->vectors += 1u;
    }
    if (ok && (counts->lanes < 1000000u || counts->unfit < 10000u || counts->several < 1000u || counts->nothing < 1000u || counts->cancels < 1000u || counts->moved < 1000u))
    {
        fprintf(stderr, "FAIL [arithmetic]: only %u lanes against the processor, %u numbers that don't fit, %u lanes with several NaNs, %u without a result, %u that cancel and %u undefined elements that move\n",
                counts->lanes, counts->unfit, counts->several, counts->nothing, counts->cancels, counts->moved);
        ok = false;
    }
    return ok;
}

// Cases that the design's reviews named, or that a mistake would get wrong while random numbers seldom do. A and B or a third operand by their bits.
static bool wf_test_arith_named(void)
{
    static const struct
    {
        const char* name;
        uint32_t imm;
        uint64_t a;
        uint64_t b;
        uint64_t c;
        uint64_t r;
    } cases[] = {
        // Truncated first, and only then asked whether the type holds it: 1.75, -0.75, and to 32 bits 2^31 - 0.5, 2^31, -2^31 - 0.5 and -2^31 - 1.
        { "cvt.f64.i32", 0u, UINT64_C(0x3FFC000000000000), 0u, 0u, 1u },
        { "cvt.f64.u32", 0u, UINT64_C(0xBFE8000000000000), 0u, 0u, 0u },
        { "cvt.f64.u64", 0u, UINT64_C(0xBFE8000000000000), 0u, 0u, 0u },
        { "cvt.f64.u32", 0u, UINT64_C(0xBFF0000000000000), 0u, 0u, UINT32_MAX },
        { "cvt.f64.i32", 0u, UINT64_C(0x41DFFFFFFFE00000), 0u, 0u, INT32_MAX },
        { "cvt.f64.i32", 0u, UINT64_C(0x41E0000000000000), 0u, 0u, UINT64_C(0x80000000) },
        { "cvt.f64.i32", 0u, UINT64_C(0xC1E0000000100000), 0u, 0u, UINT64_C(0x80000000) },
        { "cvt.f64.i32", 0u, UINT64_C(0xC1E0000000200000), 0u, 0u, UINT64_C(0x80000000) },
        { "cvt.f64.u32", 0u, UINT64_C(0x41EFFFFFFFF00000), 0u, 0u, UINT32_MAX },
        { "cvt.f32.i64", 0u, UINT64_C(0xDF000000), 0u, 0u, UINT64_C(0x8000000000000000) },
        // -1.25 down, up, towards 0 and to nearest; -0.25 up, which stays below 0; 2.5 and 3.5 to nearest, which both give an even number.
        { "round.f64", 9u, UINT64_C(0xBFF4000000000000), 0u, 0u, UINT64_C(0xC000000000000000) },
        { "round.f64", 10u, UINT64_C(0xBFF4000000000000), 0u, 0u, UINT64_C(0xBFF0000000000000) },
        { "round.f64", 11u, UINT64_C(0xBFF4000000000000), 0u, 0u, UINT64_C(0xBFF0000000000000) },
        { "round.f64", 8u, UINT64_C(0xBFF4000000000000), 0u, 0u, UINT64_C(0xBFF0000000000000) },
        { "round.f64", 10u, UINT64_C(0xBFD0000000000000), 0u, 0u, UINT64_C(0x8000000000000000) },
        { "round.f32", 8u, UINT64_C(0x40200000), 0u, 0u, UINT64_C(0x40000000) },
        { "round.f32", 8u, UINT64_C(0x40600000), 0u, 0u, UINT64_C(0x40800000) },
        // (1 + 2^-52) * 1.5 lies right between two numbers, and the least one below or above decides. The same for float.
        { "madd.f64", 0u, UINT64_C(0x3FF0000000000001), UINT64_C(0x3FF8000000000000), UINT64_C(0x8000000000000001), UINT64_C(0x3FF8000000000001) },
        { "madd.f64", 0u, UINT64_C(0x3FF0000000000001), UINT64_C(0x3FF8000000000000), UINT64_C(0x0000000000000001), UINT64_C(0x3FF8000000000002) },
        { "madd.f32", 0u, UINT64_C(0x3F800001), UINT64_C(0x3FC00000), UINT64_C(0x80000001), UINT64_C(0x3FC00001) },
        { "madd.f32", 0u, UINT64_C(0x3F800001), UINT64_C(0x3FC00000), UINT64_C(0x00000001), UINT64_C(0x3FC00002) },
        // 1 * 1 + 1 has a carry; the least number times itself is far below every number, but not nothing; 1 * 1 - 1 is 0 and not -0.
        { "madd.f64", 0u, UINT64_C(0x3FF0000000000000), UINT64_C(0x3FF0000000000000), UINT64_C(0x3FF0000000000000), UINT64_C(0x4000000000000000) },
        { "madd.f32", 0u, UINT64_C(0x3F800000), UINT64_C(0x3F800000), UINT64_C(0x3F800000), UINT64_C(0x40000000) },
        { "nmadd.f64", 0u, 1u, 1u, 0u, UINT64_C(0x8000000000000000) },
        { "madd.f64", 0u, 1u, 1u, UINT64_C(0x8000000000000001), UINT64_C(0x8000000000000001) },
        { "msub.f64", 0u, UINT64_C(0x3FF0000000000000), UINT64_C(0x3FF0000000000000), UINT64_C(0x3FF0000000000000), 0u },
        // Infinity times 0, and that with a NaN beside it, whose sign stays although the product is negated.
        { "madd.f64", 0u, UINT64_C(0x7FF0000000000000), 0u, UINT64_C(0x3FF0000000000000), UINT64_C(0xFFF8000000000000) },
        { "nmsub.f64", 0u, UINT64_C(0x7FF0000000000001), UINT64_C(0x3FF0000000000000), UINT64_C(0x3FF0000000000000), UINT64_C(0x7FF8000000000001) },
        // Of 0 and -0, and of a number and a NaN, the second one, whichever it is.
        { "min.f64", 0u, UINT64_C(0x8000000000000000), 0u, 0u, 0u },
        { "max.f64", 0u, 0u, UINT64_C(0x8000000000000000), 0u, UINT64_C(0x8000000000000000) },
        { "min.f32", 0u, UINT64_C(0x3F800000), UINT64_C(0x7F800001), 0u, UINT64_C(0x7F800001) },
        { "max.f32", 0u, UINT64_C(0x7F800001), UINT64_C(0x3F800000), 0u, UINT64_C(0x3F800000) },
        // Counts of the width and more, and one that is huge.
        { "shl.d", 0u, 1u, 31u, 0u, UINT64_C(0x80000000) },
        { "shl.d", 0u, 1u, 32u, 0u, 0u },
        { "shr.q", 0u, UINT64_MAX, 64u, 0u, 0u },
        { "sar.w", 0u, UINT64_C(0x8000), UINT64_C(0xFFFF), 0u, UINT64_C(0xFFFF) },
        { "sqrt.f64", 0u, UINT64_C(0x4000000000000000), 0u, 0u, UINT64_C(0x3FF6A09E667F3BCD) },
        { "sqrt.f64", 0u, UINT64_C(0xBFF0000000000000), 0u, 0u, UINT64_C(0xFFF8000000000000) },
        { "sqrt.f32", 0u, UINT64_C(0x80000000), 0u, 0u, UINT64_C(0x80000000) },
        // 2^53 + 1 is between two doubles, and 2^24 + 1 between two floats. 2^60 + 2^36 + 1 would round to another float by way of a double.
        { "cvt.i64.f64", 0u, UINT64_C(0x20000000000001), 0u, 0u, UINT64_C(0x4340000000000000) },
        { "cvt.i32.f32", 0u, 16777217u, 0u, 0u, UINT64_C(0x4B800000) },
        { "cvt.u64.f32", 0u, UINT64_C(0x1000001000000001), 0u, 0u, UINT64_C(0x5D800001) },
        { "cvt.u64.f64", 0u, UINT64_MAX, 0u, 0u, UINT64_C(0x43F0000000000000) },
        // Signed and unsigned 16-bit high products at the ends of their ranges.
        { "pmulhw", 0u, 0x8000u, 0x8000u, 0u, 0x4000u },
        { "pmulhw", 0u, 0x8000u, 0x7FFFu, 0u, 0xC000u },
        { "pmulhw", 0u, 0xFFFFu, 0xFFFFu, 0u, 0x0000u },
        { "pmulhw", 0u, 0xFFFFu, 0x0001u, 0u, 0xFFFFu },
        { "pmulhw", 0u, 0x7FFFu, 0x7FFFu, 0u, 0x3FFFu },
        { "pmulhuw", 0u, 0x8000u, 0x8000u, 0u, 0x4000u },
        { "pmulhuw", 0u, 0x8000u, 0x7FFFu, 0u, 0x3FFFu },
        { "pmulhuw", 0u, 0xFFFFu, 0xFFFFu, 0u, 0xFFFEu },
        { "pmulhuw", 0u, 0xFFFFu, 0x0001u, 0u, 0x0000u },
        { "pmulhuw", 0u, 0x7FFFu, 0x7FFFu, 0u, 0x3FFFu },
    };
    bool ok = true;
    for (uint32_t k = 0u; k < sizeof(cases) / sizeof(cases[0]); k += 1u)
    {
        const WfTestArith t = wf_test_arith_of(wf_test_operation(cases[k].name));
        uint32_t from = 0u;
        uint32_t width = 0u;
        uint8_t in[6][64] = { 0 };
        uint8_t got[2][64];
        uint64_t any = 0u;
        (void)wf_test_arith_form(&t, 64u, &from, &width);
        const uint32_t last = (t.from >= t.to ? from / t.from : width / t.to) - 1u;
        wf_test_put_lane(in[0], last, t.from, cases[k].a);
        wf_test_put_lane(in[2], last, t.from, cases[k].b);
        wf_test_put_lane(in[4], last, t.from, cases[k].c);
        wf_interp_vec_bytes(wf_ir_vec_pack(t.what, cases[k].imm), from, width, in, got);
        const uint64_t integers = wf_test_arith_lane(&t, cases[k].imm, cases[k].a, cases[k].b, cases[k].c, &any);
        const uint64_t interpreter = wf_test_lane_at(got[0], last, t.to);
        if (integers != cases[k].r || interpreter != cases[k].r || any != 0u)
        {
            fprintf(stderr, "FAIL [arithmetic]: case %u, %s: 0x%llx in integer code and 0x%llx in the interpreter, not 0x%llx\n", k, cases[k].name, (unsigned long long)integers,
                    (unsigned long long)interpreter, (unsigned long long)cases[k].r);
            ok = false;
        }
    }
    return ok;
}

// Which lanes of a result are undefined because of one undefined bit in an operand: only those that it reaches.
static bool wf_test_arith_undefined(void)
{
    static const struct
    {
        const char* name;
        uint32_t imm;
        uint32_t index; // every index of a permute
        uint32_t operand;
        uint32_t lane; // of that operand, and the bit
        uint32_t bit;
        uint64_t lanes; // of the result
    } cases[] = {
        // Every index takes element 3, or none does.
        { "perm.d", 0u, 3u, 1u, 3u, 7u, 0xFFFFu },
        { "perm.d", 0u, 2u, 1u, 3u, 7u, 0u },
        { "perm.b", 0u, 3u, 1u, 3u, 7u, UINT64_MAX },
        // An index of 16 lanes has four bits, and with a second table one more, which says which.
        { "perm.d", 0u, 2u, 0u, 5u, 4u, 0u },
        { "perm.d", 0u, 2u, 0u, 5u, 3u, UINT64_C(1) << 5 },
        { "perm2.d", 0u, 19u, 2u, 3u, 0u, 0xFFFFu },
        { "perm2.d", 0u, 19u, 0u, 3u, 0u, 0u },
        { "perm2.d", 0u, 3u, 0u, 3u, 0u, 0xFFFFu },
        { "perm2.d", 0u, 3u, 1u, 9u, 4u, UINT64_C(1) << 9 },
        { "perm2.d", 0u, 3u, 1u, 9u, 5u, 0u },
        { "perm2.q", 0u, 9u, 1u, 7u, 3u, UINT64_C(1) << 7 },
        { "perm2.q", 0u, 9u, 1u, 7u, 4u, 0u },
        // By bytes.
        { "join", 0u, 0u, 1u, 5u, 1u, UINT64_C(1) << 37 },
        { "join", 0u, 0u, 0u, 5u, 1u, UINT64_C(1) << 5 },
        { "quarter", 2u, 0u, 0u, 31u, 1u, 0u },
        { "quarter", 2u, 0u, 0u, 33u, 1u, UINT64_C(1) << 1 },
        { "madd.f32", 0u, 0u, 1u, 2u, 30u, UINT64_C(1) << 2 },
        { "min.f64", 0u, 0u, 1u, 7u, 0u, UINT64_C(1) << 7 },
        { "cvt.i32.f64", 0u, 0u, 0u, 7u, 0u, UINT64_C(1) << 7 },
        { "cvt.f64.f32", 0u, 0u, 0u, 7u, 0u, UINT64_C(1) << 7 },
        // An integer that changes its size takes the bit along: not one that is cut off, and a sign with all that it fills.
        { "trunc.dw", 0u, 0u, 0u, 4u, 16u, 0u },
        { "trunc.dw", 0u, 0u, 0u, 4u, 15u, UINT64_C(1) << 4 },
        { "sext.bd", 0u, 0u, 0u, 9u, 7u, UINT64_C(1) << 9 },
        { "pmulhw", 0u, 0u, 0u, 3u, 0u, UINT64_C(1) << 3 },
        { "pmulhuw", 0u, 0u, 1u, 11u, 15u, UINT64_C(1) << 11 },
    };
    bool ok = true;
    for (uint32_t k = 0u; k < sizeof(cases) / sizeof(cases[0]); k += 1u)
    {
        const WfTestArith t = wf_test_arith_of(wf_test_operation(cases[k].name));
        const uint32_t indexes = t.kind == WF_TEST_PERM2 ? 2u : 0u;
        uint32_t from = 0u;
        uint32_t width = 0u;
        uint8_t in[6][64] = { 0 };
        uint8_t got[2][64];
        uint64_t lanes = 0u;
        (void)wf_test_arith_form(&t, 64u, &from, &width);
        for (uint32_t i = 0u; i < from / t.from; i += 1u)
        {
            wf_test_put_lane(in[indexes], i, t.from, cases[k].index);
        }
        wf_test_put_lane(in[2u * cases[k].operand + 1u], cases[k].lane, t.from, UINT64_C(1) << cases[k].bit);
        wf_interp_vec_bytes(wf_ir_vec_pack(t.what, cases[k].imm), from, width, in, got);
        for (uint32_t i = 0u; i < 64u / t.to; i += 1u)
        {
            lanes |= wf_test_lane_at(got[1], i, t.to) != 0u ? UINT64_C(1) << i : 0u;
        }
        if (lanes != cases[k].lanes)
        {
            fprintf(stderr, "FAIL [arithmetic]: undefined case %u, %s: lanes 0x%llx and not 0x%llx\n", k, cases[k].name, (unsigned long long)lanes, (unsigned long long)cases[k].lanes);
            ok = false;
        }
    }
    // A conversion to four lanes of 32 bits reads four of 16 bytes, and one to four of 32 bits leaves zeros above those.
    uint8_t in[6][64] = { 0 };
    uint8_t got[2][64];
    memset(in[1] + 4, 0xFF, 12u);
    wf_interp_vec_bytes(wf_ir_vec_pack(WF_VEC_ZEXTBD, 0u), 16u, 16u, in, got);
    const bool reads = wf_interp_bytes_defined(got[1], 16u);
    memset(in[1], 0xFF, 16u);
    wf_interp_vec_bytes(wf_ir_vec_pack(WF_VEC_CVTF64F32, 0u), 16u, 16u, in, got);
    const bool zeros = wf_interp_bytes_defined(got[1] + 8, 8u) && wf_test_lane_at(got[0], 1u, 8u) == 0u && !wf_interp_bytes_defined(got[1], 4u);
    if (!reads || !zeros)
    {
        fprintf(stderr, "FAIL [arithmetic]: %s\n", reads ? "what a shorter result doesn't fill is no zero" : "a conversion reads lanes above its own");
        ok = false;
    }
    return ok;
}

// The verifier takes each operation on the types that its instructions have and on no others, with all immediates that it has.
static bool wf_test_arith_types(uint32_t* refused)
{
    static const uint8_t vectors[4] = { WF_IR_TY_V128, WF_IR_TY_V256, WF_IR_TY_V512, WF_IR_TY_K16 };
    static const uint32_t bytes[4] = { 16u, 32u, 64u, 0u };
    bool ok = true;
    for (uint32_t c = 0u; c < (WF_VEC_COUNT - WF_VEC_SHLW) * 64u; c += 1u)
    {
        const WfTestArith t = wf_test_arith_of(WF_VEC_SHLW + c / 64u);
        const uint32_t f = c % 4u;
        const uint32_t w = c / 4u % 4u;
        const uint32_t o = c / 16u % 4u; // the type of what follows the first operand
        const uint32_t operands = wf_test_arith_operands(&t);
        const uint8_t op = operands == 1u ? WF_IR_OP_VEC_UN : operands == 2u ? WF_IR_OP_VEC_BIN : WF_IR_OP_VEC_TER;
        bool there = false;
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            uint32_t from = 0u;
            uint32_t width = 0u;
            there = there || (wf_test_arith_form(&t, 16u << k, &from, &width) && from == bytes[f] && width == bytes[w] && (operands == 1u || o == f));
        }
        // perm.d and perm.q have no instruction on 16 bytes, which is a question of the target.
        there = there || (t.kind == WF_TEST_PERM && t.to >= 4u && f == 0u && w == 0u && o == 0u);
        const uint32_t first = t.kind == WF_TEST_ROUND ? 8u : 0u;
        const uint32_t last = t.kind == WF_TEST_ROUND ? 11u : t.kind == WF_TEST_QUARTER ? 3u : 0u;
        for (uint32_t imm = 0u; imm < 16u; imm += 1u)
        {
            const uint32_t word = wf_ir_vec_pack(t.what, imm);
            const bool got = wf_verify_vec(op, vectors[w], vectors[f], vectors[o], vectors[o], word);
            const bool other = wf_verify_vec(op == WF_IR_OP_VEC_UN ? WF_IR_OP_VEC_BIN : WF_IR_OP_VEC_UN, vectors[w], vectors[f], vectors[o], vectors[o], word);
            const bool want = there && imm >= first && imm <= last;
            *refused += got ? 0u : 1u;
            if (got != want || other)
            {
                fprintf(stderr, "FAIL [arithmetic]: %s imm %u from %u to %u bytes with %u more is %s\n", wf_ir_vec_names[t.what], imm, bytes[f], bytes[w], bytes[o], got ? "taken" : other ? "taken by another opcode" : "refused");
                ok = false;
            }
        }
    }
    return ok;
}

// The verifier takes each on a target that has the instruction, at the length of its longest vector, and on no other. The manual's features by kind.
static bool wf_test_arith_targets(uint32_t* accepted)
{
    static const uint64_t targets[] = {
        BUSTER_WF_ISA_MASK_V2,
        BUSTER_WF_ISA_MASK_V2 | BUSTER_WF_ISA_AVX,
        BUSTER_WF_ISA_MASK_V2 | BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_FMA,
        BUSTER_WF_ISA_MASK_V3,
        BUSTER_WF_ISA_MASK_V3 | BUSTER_WF_ISA_AVX512F,
        BUSTER_WF_ISA_MASK_V3 | BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512VL,
        BUSTER_WF_ISA_MASK_V3 | BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512DQ,
        BUSTER_WF_ISA_MASK_V3 | BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512BW | BUSTER_WF_ISA_AVX512VL,
        BUSTER_WF_ISA_MASK_V4,
        BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_AVX512VBMI,
        BUSTER_WF_ISA_MASK_ZNVER5,
    };
    static const uint8_t vectors[3] = { WF_IR_TY_V128, WF_IR_TY_V256, WF_IR_TY_V512 };
    bool ok = true;
    for (uint32_t c = 0u; c < (WF_VEC_COUNT - WF_VEC_SHLW) * 3u; c += 1u)
    {
        const WfTestArith t = wf_test_arith_of(WF_VEC_SHLW + c / 3u);
        const uint32_t longest = 16u << (c % 3u);
        uint32_t from = 0u;
        uint32_t width = 0u;
        if (!wf_test_arith_form(&t, longest, &from, &width))
        {
            continue;
        }
        const uint32_t larger = t.from > t.to ? t.from : t.to;
        const bool words = !t.real && larger == 2u && t.kind != WF_TEST_FROM_INT;
        const bool bytes_alone = !t.real && larger == 1u && t.kind != WF_TEST_JOIN && t.kind != WF_TEST_QUARTER;
        const bool permutes = t.kind == WF_TEST_PERM || t.kind == WF_TEST_PERM2;
        const bool long_integer = (t.kind == WF_TEST_FROM_INT && t.from == 8u) || (t.kind == WF_TEST_TO_INT && t.to == 8u);
        const bool unsigned_real = (t.kind == WF_TEST_FROM_INT || t.kind == WF_TEST_TO_INT) && !t.with_sign;
        const uint64_t avx512 = BUSTER_WF_ISA_AVX512F | (longest == 64u ? 0u : BUSTER_WF_ISA_AVX512VL) | (words || (bytes_alone && !permutes) ? BUSTER_WF_ISA_AVX512BW : 0u) |
                                (bytes_alone && permutes ? BUSTER_WF_ISA_AVX512VBMI : 0u) | (long_integer ? BUSTER_WF_ISA_AVX512DQ : 0u);
        // What AVX has: floating point at both lengths, but for unsigned and long integers and the rounding that takes a scale; integers on 16 bytes, and
        // AVX2 the longer ones, shifts by lane and the permute of eight lanes.
        const bool shifts = t.kind == WF_TEST_SHIFT && t.to >= 4u && !(t.with_sign && t.to == 8u);
        const bool narrows = t.kind == WF_TEST_RESIZE && t.from > t.to;
        const bool reals = t.real || t.kind == WF_TEST_FROM_INT;
        const bool never = longest == 64u || long_integer || unsigned_real || t.kind == WF_TEST_ROUND || t.kind == WF_TEST_PERM2 || t.kind == WF_TEST_QUARTER || narrows ||
                           (t.kind == WF_TEST_SHIFT && !shifts) || (t.kind == WF_TEST_PERM && t.to != 4u) || (t.kind == WF_TEST_LESSER && !t.real && t.to == 8u);
        const uint64_t vex = t.kind == WF_TEST_FUSED ? BUSTER_WF_ISA_FMA : reals ? BUSTER_WF_ISA_AVX : longest == 16u && !shifts ? BUSTER_WF_ISA_AVX : BUSTER_WF_ISA_AVX2;
        for (uint32_t k = 0u; k < sizeof(targets) / sizeof(targets[0]); k += 1u)
        {
            const bool want = (t.kind == WF_TEST_MULHI && longest == 16u) || (!never && (targets[k] & vex) == vex) || (targets[k] & avx512) == avx512;
            const bool got = wf_verify_vec_target(wf_ir_vec_pack(t.what, 0u), vectors[__builtin_ctz(width) - 4], vectors[__builtin_ctz(from) - 4], targets[k]);
            *accepted += got ? 1u : 0u;
            if (got != want)
            {
                fprintf(stderr, "FAIL [arithmetic]: %s from %u to %u bytes is %s for the features 0x%llx\n", wf_ir_vec_names[t.what], from, width, got ? "there" : "refused", (unsigned long long)targets[k]);
                ok = false;
            }
        }
    }
    return ok;
}

// The error of the verifier for a function with ROWS from %1 on for TARGET, 0 if it takes them. %0 is an address.
static uint8_t wf_test_arith_error(const char* target, const char* rows)
{
    char text[1024];
    char err[256];
    uint8_t error = UINT8_MAX;
    WfOptModule mod;
    WfOptIrArena scratch;
    snprintf(text, sizeof(text), "fn @f(ptr) -> void [auto, %s] {\nbb0:\n  %%0:ptr = param 0\n%s  ret\n}\n", target, rows);
    if (wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20))
    {
        if (wf_opt_parse_ir(text, strlen(text), &mod, err, sizeof(err)))
        {
            const WfOptVerifyResult v = wf_opt_verify_module(&scratch, &mod);
            error = v.ok ? 0u : v.err;
        }
        else
        {
            fprintf(stderr, "FAIL [arithmetic]: %s in\n%s", err, rows);
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_mod_destroy(&mod);
    }
    return error;
}

// What the verifier says about a few rows in a whole function. The first of each pair is right but for one thing in the second.
static bool wf_test_arith_refusals(void)
{
    static const struct
    {
        const char* target;
        const char* rows;
        uint8_t error;
    } cases[] = {
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v256 = vec.un trunc.dw %1 imm 0\n", 0u },
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v128 = vec.un trunc.dw %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        // No value of 64 bytes is there without all of v4, whatever one instruction asks for, and a shorter conversion is.
        { "x86-64-v3", "  %1:v256 = undef\n  %2:v128 = vec.un cvt.f64.f32 %1 imm 0\n", 0u },
        { "x86-64-v3", "  %1:v512 = undef\n  %2:v256 = vec.un cvt.f64.f32 %1 imm 0\n", WF_VERIFY_ERR_FEATURES },
        { "x86-64-v3", "  %1:v256 = undef\n  %2:v128 = vec.un cvt.f64.u32 %1 imm 0\n", WF_VERIFY_ERR_FEATURES },
        { "znver5", "  %1:v512 = undef\n  %2:v512 = vec.bin perm.b %1, %1 imm 0\n", 0u },
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v512 = vec.bin perm.b %1, %1 imm 0\n", WF_VERIFY_ERR_FEATURES },
        // A fused operation's third operand is a vector, and a blend's still a mask.
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v512 = vec.ter madd.f32 %1, %1, %1 imm 0\n", 0u },
        { "x86-64-v4", "  %1:v512 = undef\n  %2:k16 = iconst 1\n  %3:v512 = vec.ter madd.f32 %1, %1, %2 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v512 = vec.ter blend.d %1, %1, %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v256 = undef\n  %3:v512 = vec.ter perm2.d %1, %1, %2 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        // Which operand is written over is B2's business, and no immediate here.
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v512 = vec.ter madd.f32 %1, %1, %1 imm 2\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v512 = vec.un round.f32 %1 imm 11\n", 0u },
        { "x86-64-v4", "  %1:v512 = undef\n  %2:v512 = vec.un round.f32 %1 imm 3\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "x86-64-v4", "  %1:v256 = undef\n  %2:v512 = vec.bin join %1, %1 imm 0\n", 0u },
        { "x86-64-v4", "  %1:v256 = undef\n  %2:v128 = undef\n  %3:v512 = vec.bin join %1, %2 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
    };
    bool ok = true;
    for (uint32_t k = 0u; k < sizeof(cases) / sizeof(cases[0]); k += 1u)
    {
        const uint8_t error = wf_test_arith_error(cases[k].target, cases[k].rows);
        if (error != cases[k].error)
        {
            fprintf(stderr, "FAIL [arithmetic]: error %u and not %u for %s in\n%s", (unsigned)error, (unsigned)cases[k].error, cases[k].target, cases[k].rows);
            ok = false;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Division
// ---------------------------------------------------------------------------

typedef struct WfTestDivision WfTestDivision;
struct WfTestDivision
{
    WfOptModule mod;
    WfOptInterpResult res;
    WfInterpState st;
    WfInterpObj* room; // the dividends, the divisors, the quotients and the remainders, 64 bytes each
    uint32_t lane;
    bool with_sign;
    uint32_t filled;
    uint32_t mode; // how to round: to nearest, down, up, towards 0
    uint64_t compared;
    uint64_t wrong;
};

// Has the host, and so the interpreter, round in MODE. The register as it was.
static uint32_t wf_test_set_rounding(uint32_t mode)
{
    const uint32_t was = _mm_getcsr();
    _mm_setcsr((was & ~UINT32_C(0x6000)) | mode << 13);
    return was;
}

// Whether the interpreter rounds in MODE then: 5/3 and -5/3 tell the four apart.
static bool wf_test_rounds(uint32_t mode)
{
    static const uint64_t want[4][2] = {
        { UINT64_C(0x3FFAAAAAAAAAAAAB), UINT64_C(0xBFFAAAAAAAAAAAAB) },
        { UINT64_C(0x3FFAAAAAAAAAAAAA), UINT64_C(0xBFFAAAAAAAAAAAAB) },
        { UINT64_C(0x3FFAAAAAAAAAAAAB), UINT64_C(0xBFFAAAAAAAAAAAAA) },
        { UINT64_C(0x3FFAAAAAAAAAAAAA), UINT64_C(0xBFFAAAAAAAAAAAAA) },
    };
    static const double numbers[2][2] = { { 5.0, -5.0 }, { 3.0, 3.0 } };
    uint8_t in[6][64] = { 0 };
    uint8_t out[2][64];
    memcpy(in[0], numbers[0], sizeof(numbers[0]));
    memcpy(in[2], numbers[1], sizeof(numbers[1]));
    const uint32_t was = wf_test_set_rounding(mode);
    wf_interp_vec_bytes(wf_ir_vec_pack(WF_VEC_DIVPD, 0u), 16u, 16u, in, out);
    _mm_setcsr(was);
    return memcmp(out[0], want[mode], sizeof(want[mode])) == 0;
}

// Runs the lanes that are there, and compares them with C's / and %, which nothing asks where C has no answer: those lanes only stand beside.
static void wf_test_divide(WfTestDivision* d)
{
    const uint32_t lanes = 64u / d->lane;
    const uint64_t ones = wf_test_ones(d->lane);
    for (uint32_t i = d->filled; i < lanes; i += 1u)
    {
        wf_test_put_lane(d->room->data, i, d->lane, i);
        wf_test_put_lane(d->room->data + 64, i, d->lane, 0u);
    }
    const uint32_t was = wf_test_set_rounding(d->mode);
    wf_interp_call(&d->st, wf_opt_mod_find_sym(&d->mod, "divide", 6u), NULL, 0u);
    _mm_setcsr(was);
    for (uint32_t i = 0u; i < d->filled; i += 1u)
    {
        const uint64_t a = wf_test_lane_at(d->room->data, i, d->lane);
        const uint64_t b = wf_test_lane_at(d->room->data + 64, i, d->lane);
        const bool overflows = d->with_sign && a == wf_test_sign(d->lane) && b == ones;
        if (b != 0u && !overflows)
        {
            const int64_t x = (int64_t)wf_interp_lane_extended(a, d->lane, true);
            const int64_t y = (int64_t)wf_interp_lane_extended(b, d->lane, true);
            const uint64_t quotient = d->with_sign ? (uint64_t)(x / y) & ones : a / b;
            const uint64_t rest = d->with_sign ? (uint64_t)(x % y) & ones : a % b;
            d->wrong += quotient != wf_test_lane_at(d->room->data + 128, i, d->lane) || rest != wf_test_lane_at(d->room->data + 192, i, d->lane) ? 1u : 0u;
            d->compared += 1u;
        }
    }
    d->filled = 0u;
}

static void wf_test_division_pair(WfTestDivision* d, uint64_t a, uint64_t b)
{
    wf_test_put_lane(d->room->data, d->filled, d->lane, a);
    wf_test_put_lane(d->room->data + 64, d->filled, d->lane, b);
    d->filled += 1u;
    if (d->filled == 64u / d->lane)
    {
        wf_test_divide(d);
    }
}

// Divides pairs with integers of LANE bytes: all of them for bytes, and else those of numbers that are at most 3 away from a power of two, and with
// RANDOM others, all with the host rounding in MODE. *COMPARED counts those with an answer. How many are wrong, or UINT64_MAX if the function
// doesn't run.
static uint64_t wf_test_division(uint32_t lane, bool with_sign, enum WfDivisionMistake mistake, uint32_t mode, uint32_t random, uint64_t* compared)
{
    char text[8192];
    char err[256] = "no memory";
    uint64_t wrong = UINT64_MAX;
    WfTestDivision* const d = (WfTestDivision*)calloc(1u, sizeof(*d));
    WfOptIrArena scratch;
    const int head = snprintf(text, sizeof(text), "global @room bss align 64 size 256\nfn @divide() -> void [auto, x86-64-v4] {\nbb0:\n  %%0:ptr = symaddr @room\n  %%1:i64 = iconst 64\n"
                                                  "  %%2:ptr = ptradd %%0, %%1\n  %%3:i64 = iconst 128\n  %%4:ptr = ptradd %%0, %%3\n  %%5:i64 = iconst 192\n  %%6:ptr = ptradd %%0, %%5\n"
                                                  "  %%7:v512 = load %%0 align 64 alias 0\n  %%8:v512 = load %%2 align 64 alias 0\n");
    WfDivisionText t = { .out = text, .room = sizeof(text), .used = (size_t)head, .row = 9u };
    uint32_t quotient = 0u;
    uint32_t rest = 0u;
    wf_put_division(&t, lane, with_sign, mistake, 7u, 8u, &quotient, &rest);
    const int tail = t.used < t.room ? snprintf(text + t.used, t.room - t.used, "  store %%4, %%%u align 64 alias 0\n  store %%6, %%%u align 64 alias 0\n  ret\n}\n", quotient, rest) : -1;
    const bool opened = d != NULL && tail > 0 && (size_t)tail < t.room - t.used && wf_opt_mod_init(&d->mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20);
    const bool read = opened && wf_opt_parse_ir(text, strlen(text), &d->mod, err, sizeof(err));
    const WfOptVerifyResult v = read ? wf_opt_verify_module(&scratch, &d->mod) : (WfOptVerifyResult){ .ok = false };
    if (v.ok)
    {
        wf_interp_open(&d->st, &d->mod, BUSTER_WF_INTERP_VA_OBJ_BASE, 0u, &d->res);
        d->room = wf_interp_find_obj_by_page(&d->st, d->st.sym_addr[0]);
        d->lane = lane;
        d->with_sign = with_sign;
        d->mode = mode;
        uint64_t near[64u * 7u];
        uint32_t count = 0u;
        uint64_t seed = UINT64_C(0xE7037ED1A0B428DB);
        for (uint32_t k = 0u; k < 8u * lane * 7u && lane != 1u; k += 1u)
        {
            const uint64_t value = ((UINT64_C(1) << (k / 7u)) + k % 7u - 3u) & wf_test_ones(lane);
            near[count] = value;
            count += 1u;
        }
        for (uint32_t k = 0u; k < count * count; k += 1u)
        {
            wf_test_division_pair(d, near[k / count], near[k % count]);
        }
        for (uint32_t k = 0u; k < 65536u && lane == 1u; k += 1u)
        {
            wf_test_division_pair(d, k >> 8, k & 255u);
        }
        for (uint32_t k = 0u; k < random; k += 1u)
        {
            // Of any size, and every third dividend next to a multiple.
            const uint64_t r = wf_test_next(&seed);
            const uint64_t b = (wf_test_next(&seed) & wf_test_ones(lane)) >> (r % (8u * lane));
            const uint64_t a = (wf_test_next(&seed) & wf_test_ones(lane)) >> ((r >> 8) % (8u * lane));
            wf_test_division_pair(d, b != 0u && (r >> 16) % 3u == 0u ? a / b * b + ((r >> 24) & 3u) - 1u : a, b);
        }
        if (d->filled != 0u)
        {
            wf_test_divide(d);
        }
        wrong = d->res.ok ? d->wrong : UINT64_MAX;
        *compared += d->compared;
        snprintf(err, sizeof(err), "%s", d->res.msg);
        wf_interp_close(&d->st);
        wf_opt_interp_result_destroy(&d->res);
    }
    if (wrong == UINT64_MAX)
    {
        fprintf(stderr, "FAIL [arithmetic]: a division of %u bytes doesn't run: %s %s\n", lane, err, read ? v.msg : "");
    }
    if (opened)
    {
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_mod_destroy(&d->mod);
    }
    free(d);
    return wrong;
}

// Quotients are exact however the processor rounds, as the design shows.
static bool wf_test_divisions(uint64_t* compared)
{
    bool ok = true;
    uint64_t planted = 0u;
    for (uint32_t k = 0u; k < 4u * 8u; k += 1u)
    {
        const uint32_t mode = k / 8u;
        const uint32_t lane = 1u << (k % 8u / 2u);
        const uint64_t wrong = wf_test_division(lane, (k & 1u) != 0u, WF_DIVISION_RIGHT, mode, mode == 0u ? 100000u : 20000u, compared);
        if (wrong != 0u || !wf_test_rounds(mode))
        {
            fprintf(stderr, "FAIL [arithmetic]: %llu wrong quotients of %s integers of %u bytes, rounding in mode %u%s\n", (unsigned long long)wrong, (k & 1u) != 0u ? "signed" : "unsigned", lane, mode,
                    wf_test_rounds(mode) ? "" : ", which the interpreter doesn't do");
            ok = false;
        }
    }
    // The same pairs have to show each step that is left out.
    for (uint32_t m = WF_DIVISION_RIGHT + 1u; m < WF_DIVISION_MISTAKES; m += 1u)
    {
        const uint64_t wrong = wf_test_division(8u, false, (enum WfDivisionMistake)m, 0u, 0u, &planted);
        if (wrong == 0u || wrong == UINT64_MAX)
        {
            fprintf(stderr, "FAIL [arithmetic]: a division with mistake %u goes unseen\n", m);
            ok = false;
        }
    }
    return ok;
}

static bool test_vector_arithmetic(void)
{
    WfTestArithCounts counts = { 0u };
    uint32_t refused = 0u;
    uint32_t accepted = 0u;
    uint64_t compared = 0u;
    bool ok = wf_test_arith_random(&counts);
    ok = wf_test_arith_named() && ok;
    ok = wf_test_arith_undefined() && ok;
    ok = wf_test_arith_types(&refused) && ok;
    ok = wf_test_arith_targets(&accepted) && ok;
    ok = wf_test_arith_refusals() && ok;
    ok = wf_test_divisions(&compared) && ok;
    if (ok)
    {
        printf("  [vector_arithmetic] PASS (%u operations on %u vectors, %u lanes against the processor, %u types and immediates refused, %u taken for a target, %llu quotients in four ways to round)\n",
               (uint32_t)(WF_VEC_COUNT - WF_VEC_SHLW), counts.vectors, counts.lanes, refused, accepted, (unsigned long long)compared);
    }
    return ok;
}
