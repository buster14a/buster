// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __builtin_addc{b,s,,l,ll} and __builtin_subc{b,s,,l,ll} (#6899): per-width unsigned semantics including high
// carry-in/borrow-in operands, carry-out/borrow-out stores, operand conversions, arbitrary outgoing pointers,
// aliasing, single evaluation, return types, feature queries, and preservation of generic overflow builtins.
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#if !__has_builtin(__builtin_addc) || !__has_builtin(__builtin_addcl) || !__has_builtin(__builtin_addcll)
#error missing __builtin_addc{,l,ll}
#endif
#if !__has_builtin(__builtin_subc) || !__has_builtin(__builtin_subcl) || !__has_builtin(__builtin_subcll)
#error missing __builtin_subc{,l,ll}
#endif
#if !__has_builtin(__builtin_add_overflow) || !__has_builtin(__builtin_sub_overflow) || !__has_builtin(__builtin_mul_overflow)
#error missing generic overflow builtins
#endif
#if __has_builtin(__builtin_addci) || __has_builtin(__builtin_addc128) || __has_builtin(__builtin_saddc) || __has_builtin(__builtin_uaddc)
#error unexpected addc query true
#endif
#if __has_builtin(__builtin_subci) || __has_builtin(__builtin_subc128) || __has_builtin(__builtin_addc_overflow) || __has_builtin(__builtin_subc_overflow)
#error unexpected subc query true
#endif

#if defined(__clang__) || !defined(__GNUC__) || (__GNUC__ == 4 && __GNUC_MINOR__ == 2)
#if !__has_builtin(__builtin_addcb) || !__has_builtin(__builtin_addcs) || !__has_builtin(__builtin_subcb) || !__has_builtin(__builtin_subcs)
#error missing narrow addc/subc builtins
#endif
#define CARRY_HAS_NARROW 1
#else
#if __has_builtin(__builtin_addcb) || __has_builtin(__builtin_addcs) || __has_builtin(__builtin_subcb) || __has_builtin(__builtin_subcs)
#error unexpected narrow addc/subc builtins on GCC
#endif
#define CARRY_HAS_NARROW 0
#endif

extern unsigned int g_u;
extern unsigned long g_ul;
extern unsigned long long g_ull;
#if CARRY_HAS_NARROW
extern unsigned char g_uc;
extern unsigned short g_us;
#endif

_Static_assert(_Generic(__builtin_addc(1, 2, 3, &g_u), unsigned int: 1, int: 2, unsigned long: 3, default: 0) == 1, "addc type");
_Static_assert(_Generic(__builtin_subc(1, 2, 3, &g_u), unsigned int: 1, int: 2, unsigned long: 3, default: 0) == 1, "subc type");
_Static_assert(_Generic(__builtin_addcl(1, 2, 3, &g_ul), unsigned long: 1, unsigned long long: 2, unsigned int: 3, default: 0) == 1, "addcl type");
_Static_assert(_Generic(__builtin_subcl(1, 2, 3, &g_ul), unsigned long: 1, unsigned long long: 2, unsigned int: 3, default: 0) == 1, "subcl type");
_Static_assert(_Generic(__builtin_addcll(1, 2, 3, &g_ull), unsigned long long: 1, unsigned long: 2, unsigned int: 3, default: 0) == 1, "addcll type");
_Static_assert(_Generic(__builtin_subcll(1, 2, 3, &g_ull), unsigned long long: 1, unsigned long: 2, unsigned int: 3, default: 0) == 1, "subcll type");
_Static_assert(_Generic(1 ? 5 : __builtin_addcll(1, 2, 3, &g_ull), unsigned long long: 1, unsigned long: 2, default: 0) == 1, "addcll conditional type");
_Static_assert(sizeof(__builtin_addc(1, 2, 3, 0)) == sizeof(unsigned int), "null 0 in sizeof");
_Static_assert(sizeof(__builtin_addc(1, 2, 3, (void*)0)) == sizeof(unsigned int), "null void* in sizeof");
_Static_assert(sizeof(__builtin_subcl(1, 2, 3, 1 - 1)) == sizeof(unsigned long), "null ICE in sizeof");
_Static_assert(sizeof(__builtin_subcll(1, 2, 3, 0LL)) == sizeof(unsigned long long), "null 0LL in sizeof");
_Static_assert(__builtin_constant_p(__builtin_addc(1, 2, 0, &g_u)) == 0, "addc is not constant_p");
_Static_assert(__builtin_constant_p(__builtin_subcll(1, 2, 0, &g_ull)) == 0, "subcll is not constant_p");

#if CARRY_HAS_NARROW
_Static_assert(_Generic(__builtin_addcb(1, 2, 3, &g_uc), unsigned char: 1, char: 2, signed char: 3, int: 4, default: 0) == 1, "addcb type");
_Static_assert(_Generic(__builtin_subcb(1, 2, 3, &g_uc), unsigned char: 1, char: 2, signed char: 3, int: 4, default: 0) == 1, "subcb type");
_Static_assert(_Generic(__builtin_addcs(1, 2, 3, &g_us), unsigned short: 1, short: 2, int: 3, default: 0) == 1, "addcs type");
_Static_assert(_Generic(__builtin_subcs(1, 2, 3, &g_us), unsigned short: 1, short: 2, int: 3, default: 0) == 1, "subcs type");
_Static_assert(sizeof(__builtin_addcb(1, 2, 3, 0)) == 1, "addcb size");
_Static_assert(sizeof(__builtin_addcs(1, 2, 3, 0)) == sizeof(unsigned short), "addcs size");
_Static_assert(__builtin_constant_p(__builtin_addcb(1, 2, 0, &g_uc)) == 0, "addcb is not constant_p");
#endif

static uint64_t mix64(uint64_t h, uint64_t v)
{
    return (h ^ v) * UINT64_C(0x9e3779b97f4a7c15) + UINT64_C(0x517cc1b727220a95);
}

int carry_issue_6899_repro(void)
{
    int rc = 0;
    {
        unsigned c = 0;
        volatile unsigned x = ~0u;
        if (__builtin_addc(x, 0, 1, &c) || c != 1)
        {
            rc |= 1;
        }
    }
    {
        unsigned b = 0;
        volatile unsigned x = 0u;
        if (__builtin_subc(x, 0, 1, &b) != ~0u || b != 1)
        {
            rc |= 2;
        }
    }
    {
        unsigned long c = 0;
        volatile unsigned long x = ~0ul;
        if (__builtin_addcl(x, 0, 1, &c) || c != 1)
        {
            rc |= 4;
        }
    }
    {
        unsigned long b = 0;
        volatile unsigned long x = 0ul;
        if (__builtin_subcl(x, 0, 1, &b) != ~0ul || b != 1)
        {
            rc |= 8;
        }
    }
    {
        unsigned long long c = 0;
        volatile unsigned long long x = ~0ull;
        if (__builtin_addcll(x, 0, 1, &c) || c != 1)
        {
            rc |= 16;
        }
    }
    {
        unsigned long long b = 0;
        volatile unsigned long long x = 0ull;
        if (__builtin_subcll(x, 0, 1, &b) != ~0ull || b != 1)
        {
            rc |= 32;
        }
    }
#if CARRY_HAS_NARROW
    {
        unsigned char c = 0;
        volatile unsigned char x = UCHAR_MAX;
        if (__builtin_addcb(x, 0, 1, &c) || c != 1)
        {
            rc |= 64;
        }
    }
    {
        unsigned char b = 0;
        volatile unsigned char x = 0;
        if (__builtin_subcb(x, 0, 1, &b) != UCHAR_MAX || b != 1)
        {
            rc |= 128;
        }
    }
    {
        unsigned short c = 0;
        volatile unsigned short x = USHRT_MAX;
        if (__builtin_addcs(x, 0, 1, &c) || c != 1)
        {
            rc |= 256;
        }
    }
    {
        unsigned short b = 0;
        volatile unsigned short x = 0;
        if (__builtin_subcs(x, 0, 1, &b) != USHRT_MAX || b != 1)
        {
            rc |= 512;
        }
    }
#endif
    return rc;
}

#define DEFINE_GRID_FN(FN_NAME, BUILTIN, T, MAXV)                                                        \
    uint64_t FN_NAME(void)                                                                               \
    {                                                                                                    \
        const T vals[12] = {                                                                             \
            (T)0, (T)1, (T)2, (T)3, (T)5, (T)127, (T)128,                                                \
            (T)((MAXV) / 2), (T)((MAXV) / 2 + 1), (T)((MAXV) - 2), (T)((MAXV) - 1), (T)(MAXV),           \
        };                                                                                               \
        struct                                                                                           \
        {                                                                                                \
            T pre;                                                                                       \
            T out;                                                                                       \
            T post;                                                                                      \
        } box = { (T)0xA5u, (T)0x5Au, (T)0x5Au };                                                        \
        uint64_t h = UINT64_C(0x123456789abcdef0);                                                       \
        for (int i = 0; i < 12; i += 1)                                                                  \
        {                                                                                                \
            for (int j = 0; j < 12; j += 1)                                                              \
            {                                                                                            \
                for (int k = 0; k < 12; k += 1)                                                          \
                {                                                                                        \
                    volatile T a = vals[i];                                                              \
                    volatile T b = vals[j];                                                              \
                    volatile T c = vals[k];                                                              \
                    box.pre = (T)0xA5u;                                                                  \
                    box.out = (T)(MAXV);                                                                 \
                    box.post = (T)0x5Au;                                                                 \
                    T r = BUILTIN(a, b, c, &box.out);                                                    \
                    h = mix64(h, (uint64_t)r);                                                           \
                    h = mix64(h, (uint64_t)box.out);                                                     \
                    h = mix64(h, (uint64_t)box.pre);                                                     \
                    h = mix64(h, (uint64_t)box.post);                                                    \
                }                                                                                        \
            }                                                                                            \
        }                                                                                                \
        T c0 = (T)7;                                                                                     \
        T r0 = BUILTIN((T)(MAXV), (T)(MAXV), (T)(MAXV), &c0);                                            \
        h = mix64(h, (uint64_t)r0);                                                                      \
        h = mix64(h, (uint64_t)c0);                                                                      \
        T c1 = (T)7;                                                                                     \
        T r1 = BUILTIN((T)0, (T)(MAXV), (T)(MAXV), &c1);                                                 \
        h = mix64(h, (uint64_t)r1);                                                                      \
        h = mix64(h, (uint64_t)c1);                                                                      \
        return h;                                                                                        \
    }

DEFINE_GRID_FN(carry_grid_addc, __builtin_addc, unsigned int, UINT_MAX)
DEFINE_GRID_FN(carry_grid_subc, __builtin_subc, unsigned int, UINT_MAX)
DEFINE_GRID_FN(carry_grid_addcl, __builtin_addcl, unsigned long, ULONG_MAX)
DEFINE_GRID_FN(carry_grid_subcl, __builtin_subcl, unsigned long, ULONG_MAX)
DEFINE_GRID_FN(carry_grid_addcll, __builtin_addcll, unsigned long long, ULLONG_MAX)
DEFINE_GRID_FN(carry_grid_subcll, __builtin_subcll, unsigned long long, ULLONG_MAX)
#if CARRY_HAS_NARROW
DEFINE_GRID_FN(carry_grid_addcb, __builtin_addcb, unsigned char, UCHAR_MAX)
DEFINE_GRID_FN(carry_grid_subcb, __builtin_subcb, unsigned char, UCHAR_MAX)
DEFINE_GRID_FN(carry_grid_addcs, __builtin_addcs, unsigned short, USHRT_MAX)
DEFINE_GRID_FN(carry_grid_subcs, __builtin_subcs, unsigned short, USHRT_MAX)
#endif

#define DEFINE_CHAIN_FN(FN_NAME, ADDB, SUBB, T, MAXV)                                                    \
    uint64_t FN_NAME(void)                                                                               \
    {                                                                                                    \
        T a[4] = { (T)(MAXV), (T)(MAXV), (T)0, (T)((MAXV) / 2) };                                        \
        T b[4] = { (T)1, (T)0, (T)(MAXV), (T)((MAXV) / 2 + 1) };                                         \
        T sum[4];                                                                                        \
        T diff[4];                                                                                       \
        T c = 0;                                                                                         \
        for (int i = 0; i < 4; i += 1)                                                                   \
        {                                                                                                \
            sum[i] = ADDB(a[i], b[i], c, &c);                                                            \
        }                                                                                                \
        T bw = 0;                                                                                        \
        for (int i = 0; i < 4; i += 1)                                                                   \
        {                                                                                                \
            diff[i] = SUBB(sum[i], b[i], bw, &bw);                                                       \
        }                                                                                                \
        uint64_t h = mix64((uint64_t)c, (uint64_t)bw);                                                   \
        for (int i = 0; i < 4; i += 1)                                                                   \
        {                                                                                                \
            h = mix64(h, (uint64_t)sum[i]);                                                              \
            h = mix64(h, (uint64_t)diff[i]);                                                             \
        }                                                                                                \
        return h;                                                                                        \
    }

DEFINE_CHAIN_FN(carry_chain_u32, __builtin_addc, __builtin_subc, unsigned int, UINT_MAX)
DEFINE_CHAIN_FN(carry_chain_ul, __builtin_addcl, __builtin_subcl, unsigned long, ULONG_MAX)
DEFINE_CHAIN_FN(carry_chain_ull, __builtin_addcll, __builtin_subcll, unsigned long long, ULLONG_MAX)
#if CARRY_HAS_NARROW
DEFINE_CHAIN_FN(carry_chain_u8, __builtin_addcb, __builtin_subcb, unsigned char, UCHAR_MAX)
DEFINE_CHAIN_FN(carry_chain_u16, __builtin_addcs, __builtin_subcs, unsigned short, USHRT_MAX)
#endif

static unsigned int g_eval_a;
static unsigned int g_eval_b;
static unsigned int g_eval_c;
static unsigned int g_eval_p;

static unsigned int step_a(unsigned int v)
{
    g_eval_a += 1u;
    return v;
}

static unsigned int step_b(unsigned int v)
{
    g_eval_b += 1u;
    return v;
}

static unsigned int step_c(unsigned int v)
{
    g_eval_c += 1u;
    return v;
}

static unsigned int* step_p(unsigned int* p)
{
    g_eval_p += 1u;
    return p;
}

uint64_t carry_single_eval_and_alias(void)
{
    g_eval_a = 0u;
    g_eval_b = 0u;
    g_eval_c = 0u;
    g_eval_p = 0u;
    unsigned int out = 77u;
    unsigned int r1 = __builtin_addc(step_a(~0u), step_b(2u), step_c(3u), step_p(&out));
    unsigned int r2 = __builtin_subc(step_a(0u), step_b(2u), step_c(3u), (g_eval_p += 1u, &out));

    // Aliasing: out aliases a, b, ci, or all three at once.
    unsigned int x = ~0u;
    unsigned int a1 = __builtin_addc(x, 1u, 1u, &x);
    unsigned int c1 = x;

    unsigned int y = ~0u;
    unsigned int a2 = __builtin_addc(2u, y, 3u, &y);
    unsigned int c2 = y;

    unsigned int z = ~0u;
    unsigned int a3 = __builtin_addc(1u, 2u, z, &z);
    unsigned int c3 = z;

    unsigned int w = ~0u;
    unsigned int a4 = __builtin_addc(w, w, w, &w);
    unsigned int c4 = w;

    unsigned int s = 0u;
    unsigned int s1 = __builtin_subc(s, 1u, 1u, &s);
    unsigned int sb1 = s;

    unsigned int t = ~0u;
    unsigned int* pt = &t;
    unsigned int s2 = __builtin_subc(*pt, *pt, *pt, pt);
    unsigned int sb2 = t;

    unsigned long lx = ~0ul;
    unsigned long la = __builtin_addcl(lx, lx, lx, &lx);
    unsigned long lc = lx;

    unsigned long long llx = 0ull;
    unsigned long long lls = __builtin_subcll(llx, ~0ull, ~0ull, &llx);
    unsigned long long llb = llx;

    uint64_t h = 0u;
    h = mix64(h, g_eval_a);
    h = mix64(h, g_eval_b);
    h = mix64(h, g_eval_c);
    h = mix64(h, g_eval_p);
    h = mix64(h, r1);
    h = mix64(h, r2);
    h = mix64(h, out);
    h = mix64(h, a1);
    h = mix64(h, c1);
    h = mix64(h, a2);
    h = mix64(h, c2);
    h = mix64(h, a3);
    h = mix64(h, c3);
    h = mix64(h, a4);
    h = mix64(h, c4);
    h = mix64(h, s1);
    h = mix64(h, sb1);
    h = mix64(h, s2);
    h = mix64(h, sb2);
    h = mix64(h, la);
    h = mix64(h, lc);
    h = mix64(h, lls);
    h = mix64(h, llb);
    return h;
}

#if CARRY_HAS_NARROW
uint64_t carry_narrow_alias(void)
{
    unsigned char bx = 0xffu;
    unsigned char ba = __builtin_addcb(bx, bx, bx, &bx);
    unsigned char bc = bx;
    unsigned short sx = 0u;
    unsigned short ss = __builtin_subcs(sx, 0xffffu, 0xffffu, &sx);
    unsigned short sb = sx;
    uint64_t h = 0u;
    h = mix64(h, ba);
    h = mix64(h, bc);
    h = mix64(h, ss);
    h = mix64(h, sb);
    return h;
}
#endif

__extension__ typedef unsigned __int128 carry_u128;
__extension__ typedef __int128 carry_i128;

typedef unsigned int u32_aligned __attribute__((aligned(16)));

enum carry_u32_enum
{
    CARRY_E0 = 0,
    CARRY_E1 = 1,
    CARRY_E2 = 2,
};

static unsigned int g_arr_u[3] = { 10u, 20u, 30u };
#if CARRY_HAS_NARROW
static unsigned char g_arr_uc[3] = { 10u, 20u, 30u };
static unsigned short g_arr_us[3] = { 10u, 20u, 30u };
#endif

static inline __attribute__((always_inline)) unsigned int carry_always_inline_add(unsigned int a, unsigned int b, unsigned int ci, unsigned int* co)
{
    return __builtin_addc(a, b, ci, co);
}

static uint64_t carry_restrict_helper(unsigned int* restrict p, unsigned int* const cp)
{
    unsigned int r1 = __builtin_addc(~0u, 0u, 1u, p);
    unsigned int r2 = __builtin_subc(0u, 0u, 1u, cp);
    return mix64(mix64(r1, *p), mix64(r2, *cp));
}

uint64_t carry_pointers_and_conversions(int pick)
{
    uint64_t h = 0u;

    // Arbitrary outgoing pointers: void *, decayed local & global arrays, p + k, ternary, struct member,
    // pointer-to-pointer, restrict, const-ptr, volatile-ptr, _Atomic ptr, compatible enum *, aligned typedef *.
    unsigned int c_void = 9u;
    void* vp = &c_void;
    h = mix64(h, __builtin_addc(~0u, 1u, 0u, vp));
    h = mix64(h, c_void);

    unsigned int local_arr[3] = { 5u, 6u, 7u };
    h = mix64(h, __builtin_addc(~0u, 0u, 1u, local_arr));
    h = mix64(h, local_arr[0]);
    h = mix64(h, local_arr[1]);
    h = mix64(h, __builtin_subc(1u, 2u, 0u, local_arr + 2));
    h = mix64(h, local_arr[2]);

    h = mix64(h, __builtin_addc(~0u, 0u, 1u, g_arr_u));
    h = mix64(h, g_arr_u[0]);
    h = mix64(h, g_arr_u[1]);

    unsigned int c_a = 11u;
    unsigned int c_b = 22u;
    unsigned int* pp_target = &c_a;
    unsigned int** pp = &pp_target;
    h = mix64(h, __builtin_addc(~0u, 0u, 1u, pick ? &c_a : &c_b));
    h = mix64(h, __builtin_subc(5u, 3u, 1u, *pp));
    h = mix64(h, c_a);
    h = mix64(h, c_b);

    unsigned int c_vptr = 33u;
    unsigned int* volatile vptr = &c_vptr;
    h = mix64(h, __builtin_addc(~0u, ~0u, 0u, vptr));
    h = mix64(h, c_vptr);

    unsigned int c_aptr = 44u;
    _Atomic(unsigned int*) aptr = &c_aptr;
    h = mix64(h, __builtin_subc(0u, 1u, 1u, aptr));
    h = mix64(h, c_aptr);

    unsigned int c_r1 = 55u;
    unsigned int c_r2 = 66u;
    h = mix64(h, carry_restrict_helper(&c_r1, &c_r2));

    enum carry_u32_enum ce = CARRY_E2;
    h = mix64(h, __builtin_addc(~0u, 0u, 1u, &ce));
    h = mix64(h, (uint64_t)ce);

    u32_aligned ca = 77u;
    h = mix64(h, __builtin_subc(0u, 0u, 1u, &ca));
    h = mix64(h, ca);

    // Operand conversions: negative signed, wider unsigned, float/double/long double, __int128, _Bool, bit-fields, _Atomic.
    struct
    {
        unsigned int u : 5;
        int s : 6;
        unsigned long long wide : 40;
    } bf = { 31u, -1, UINT64_C(0xffffffffff) };
    _Atomic unsigned int au = ~0u;
    volatile _Bool vb = 1;
    volatile double vd = 2.9;
    volatile float vf = 3.7f;
    volatile long double vld = 4.2L;
    volatile carry_u128 u128 = ((carry_u128)1 << 100) | UINT64_C(0x123456789abcdef0);
    volatile carry_i128 s128 = -((carry_i128)1);

    unsigned int c_conv = 0u;
    h = mix64(h, __builtin_addc(-1, -2, vb, &c_conv));
    h = mix64(h, c_conv);
    h = mix64(h, __builtin_addc(vd, vf, vld, &c_conv));
    h = mix64(h, c_conv);
    h = mix64(h, __builtin_addc(bf.u, bf.s, au, &c_conv));
    h = mix64(h, c_conv);
    h = mix64(h, __builtin_addc(u128, s128, bf.wide, &c_conv));
    h = mix64(h, c_conv);

    unsigned long cl_conv = 0ul;
    h = mix64(h, __builtin_subcl(u128, s128, vb, &cl_conv));
    h = mix64(h, cl_conv);

    unsigned long long cll_conv = 0ull;
    h = mix64(h, __builtin_addcll(u128, s128, vd, &cll_conv));
    h = mix64(h, cll_conv);

    // Nested expression & live registers around carry calls.
    unsigned int c_n1 = 0u;
    unsigned int c_n2 = 0u;
    volatile unsigned int live0 = 17u;
    volatile unsigned int live1 = 29u;
    unsigned int nested = live0 + __builtin_addc(__builtin_addc(~0u, 2u, 1u, &c_n1), live1, 3u, &c_n2) + live0 * 3u;
    h = mix64(h, nested);
    h = mix64(h, c_n1);
    h = mix64(h, c_n2);

    // Discarded return value must still execute the carry-out/borrow-out store (K-LiveDCE side-effect test).
    unsigned int c_disc1 = 9u;
    unsigned int c_disc2 = 9u;
    (void)__builtin_addc(~0u, 0u, 1u, &c_disc1);
    (void)__builtin_subc(0u, 0u, 1u, &c_disc2);
    h = mix64(h, c_disc1);
    h = mix64(h, c_disc2);

    // always_inline helper (tests -O0 always_inline expansion and B1 inlining) and unreachable null-pointer constant.
    unsigned int c_ai = 9u;
    h = mix64(h, carry_always_inline_add(~0u, 0u, 1u, &c_ai));
    h = mix64(h, c_ai);
    if (0)
    {
        (void)__builtin_addc(1u, 2u, 3u, 0);
        (void)__builtin_subcll(1ull, 2ull, 3ull, (void*)0);
    }

    // Preserve existing generic overflow builtins beside addc/subc.
    int ov_s = 0;
    unsigned int ov_u = 0u;
    long long ov_m = 0;
    h = mix64(h, (uint64_t)__builtin_add_overflow(INT_MAX, 1, &ov_s));
    h = mix64(h, (uint64_t)(unsigned int)ov_s);
    h = mix64(h, (uint64_t)__builtin_sub_overflow(0u, 1u, &ov_u));
    h = mix64(h, (uint64_t)ov_u);
    h = mix64(h, (uint64_t)__builtin_mul_overflow(LLONG_MAX, 2, &ov_m));
    h = mix64(h, (uint64_t)ov_m);
    return h;
}

#if CARRY_HAS_NARROW
uint64_t carry_narrow_pointers(void)
{
    uint64_t h = 0u;
    volatile double vd = 2.9;
    volatile float vf = 3.7f;
    volatile carry_u128 u128 = ((carry_u128)1 << 100) | UINT64_C(0x123456789abcdef0);
    volatile carry_i128 s128 = -((carry_i128)1);

    unsigned char uc_arr[3] = { 9u, 8u, 7u };
    h = mix64(h, __builtin_addcb(0xffu, 0u, 1u, uc_arr));
    h = mix64(h, uc_arr[0]);
    h = mix64(h, uc_arr[1]);
    h = mix64(h, __builtin_subcb(0u, 0u, 1u, g_arr_uc));
    h = mix64(h, g_arr_uc[0]);
    h = mix64(h, g_arr_uc[1]);

    unsigned short us_arr[3] = { 9u, 8u, 7u };
    h = mix64(h, __builtin_addcs(0xffffu, 0u, 1u, us_arr));
    h = mix64(h, us_arr[0]);
    h = mix64(h, us_arr[1]);
    h = mix64(h, __builtin_subcs(0u, 0u, 1u, g_arr_us));
    h = mix64(h, g_arr_us[0]);
    h = mix64(h, g_arr_us[1]);

    unsigned char uc_void = 42u;
    void* ucvp = &uc_void;
    h = mix64(h, __builtin_addcb(0xffu, 0xffu, 0xffu, ucvp));
    h = mix64(h, uc_void);

    unsigned short us_void = 42u;
    void* usvp = &us_void;
    h = mix64(h, __builtin_subcs(0u, 0xffffu, 0xffffu, usvp));
    h = mix64(h, us_void);

    unsigned char uc_conv = 0u;
    h = mix64(h, __builtin_addcb(u128, -1, vd, &uc_conv));
    h = mix64(h, uc_conv);

    unsigned short us_conv = 0u;
    h = mix64(h, __builtin_subcs(s128, u128, vf, &us_conv));
    h = mix64(h, us_conv);
    return h;
}
#endif
