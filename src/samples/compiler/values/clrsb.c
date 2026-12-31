// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __builtin_clrsb, __builtin_clrsbl and __builtin_clrsbll (#6757): leading redundant sign bits across int, long and
// long long, covering 0, -1, endpoints, every bit boundary, runtime sign flips, scalar conversions, result type,
// single evaluation, constant folding, file-scope initializers, feature queries and live-register pressure.
#include <limits.h>

#if !__has_builtin(__builtin_clrsb)
#error "__has_builtin(__builtin_clrsb) must be 1"
#endif
#if !__has_builtin(__builtin_clrsbl)
#error "__has_builtin(__builtin_clrsbl) must be 1"
#endif
#if !__has_builtin(__builtin_clrsbll)
#error "__has_builtin(__builtin_clrsbll) must be 1"
#endif
#if __has_builtin(__builtin_clrsb_missing) || __has_builtin(__builtin_clrsbg)
#error "unexpected __has_builtin result for unknown clrsb variant"
#endif

const int clrsb_init_vals[] = {
    __builtin_clrsb(0),
    __builtin_clrsb(-1),
    __builtin_clrsb(1),
    __builtin_clrsb(-2),
    __builtin_clrsb(INT_MAX),
    __builtin_clrsb(INT_MIN),
    __builtin_clrsb(0x40000000),
    __builtin_clrsb(-0x40000000),
    __builtin_clrsb(0x3fffffff),
    __builtin_clrsb(-0x40000001),
    __builtin_clrsbl(0L),
    __builtin_clrsbl(-1L),
    __builtin_clrsbl(1L),
    __builtin_clrsbl(-2L),
    __builtin_clrsbl(LONG_MAX),
    __builtin_clrsbl(LONG_MIN),
    __builtin_clrsbl(0x4000000000000000L),
    __builtin_clrsbl(-0x4000000000000000L),
    __builtin_clrsbl(0x3fffffffffffffffL),
    __builtin_clrsbl(-0x4000000000000001L),
    __builtin_clrsbll(0LL),
    __builtin_clrsbll(-1LL),
    __builtin_clrsbll(1LL),
    __builtin_clrsbll(-2LL),
    __builtin_clrsbll(LLONG_MAX),
    __builtin_clrsbll(LLONG_MIN),
    __builtin_clrsbll(0x0000000080000000LL),
    __builtin_clrsbll(-0x0000000080000000LL),
    __builtin_clrsbll(0x000000007fffffffLL),
    __builtin_clrsbll(-0x0000000080000001LL),
    __builtin_clrsb(1.9),
    __builtin_clrsb(-1.9),
    __builtin_clrsb(0x100000000ULL),
    __builtin_clrsb(0x1ffffffffULL),
    __builtin_clrsb(0x180000000ULL),
    __builtin_clrsbl((signed char)-1),
    __builtin_clrsbl(0xffffffffu),
    __builtin_clrsbll((signed char)-1),
    __builtin_clrsbll(0xffffffffu),
    __builtin_clrsbll(INT_MIN),
};

const int clrsb_init_count = (int)(sizeof(clrsb_init_vals) / sizeof(clrsb_init_vals[0]));

#if __has_builtin(__builtin_clrsb)
#define CLRSB_HAS_I 1
#else
#define CLRSB_HAS_I 0
#endif
#if __has_builtin(__builtin_clrsbl)
#define CLRSB_HAS_L 1
#else
#define CLRSB_HAS_L 0
#endif
#if __has_builtin(__builtin_clrsbll)
#define CLRSB_HAS_LL 1
#else
#define CLRSB_HAS_LL 0
#endif
#if __has_builtin(__builtin_clrsbg)
#define CLRSB_HAS_G 1
#else
#define CLRSB_HAS_G 0
#endif

int clrsb_feature_queries(void)
{
    return (CLRSB_HAS_I << 0) | (CLRSB_HAS_L << 1) | (CLRSB_HAS_LL << 2) | (CLRSB_HAS_G << 3);
}

int clrsb_i(int x)
{
    return __builtin_clrsb(x);
}

int clrsb_l(long x)
{
    return __builtin_clrsbl(x);
}

int clrsb_ll(long long x)
{
    return __builtin_clrsbll(x);
}

static inline int clrsb_wrap_i(int x)
{
    return __builtin_clrsb(x);
}

static inline int clrsb_wrap_l(long x)
{
    return __builtin_clrsbl(x);
}

static inline int clrsb_wrap_ll(long long x)
{
    return __builtin_clrsbll(x);
}

unsigned clrsb_fold_direct(void)
{
    unsigned acc = 0u;
    acc = acc * 67u + (unsigned)__builtin_clrsb(0);
    acc = acc * 67u + (unsigned)__builtin_clrsb(-1);
    acc = acc * 67u + (unsigned)__builtin_clrsb(1);
    acc = acc * 67u + (unsigned)__builtin_clrsb(-2);
    acc = acc * 67u + (unsigned)__builtin_clrsb(INT_MAX);
    acc = acc * 67u + (unsigned)__builtin_clrsb(INT_MIN);
    acc = acc * 67u + (unsigned)__builtin_clrsbl(0L);
    acc = acc * 67u + (unsigned)__builtin_clrsbl(-1L);
    acc = acc * 67u + (unsigned)__builtin_clrsbl(LONG_MIN);
    acc = acc * 67u + (unsigned)__builtin_clrsbll(0LL);
    acc = acc * 67u + (unsigned)__builtin_clrsbll(-1LL);
    acc = acc * 67u + (unsigned)__builtin_clrsbll(LLONG_MAX);
    return acc;
}

unsigned clrsb_fold_inlined(int k)
{
    unsigned acc = 0u;
    acc = acc * 31u + (unsigned)clrsb_wrap_i(0);
    acc = acc * 31u + (unsigned)clrsb_wrap_i(-1);
    acc = acc * 31u + (unsigned)clrsb_wrap_i(INT_MIN);
    acc = acc * 31u + (unsigned)clrsb_wrap_i(k);
    acc = acc * 31u + (unsigned)clrsb_wrap_l(0L);
    acc = acc * 31u + (unsigned)clrsb_wrap_l(-1L);
    acc = acc * 31u + (unsigned)clrsb_wrap_l((long)k);
    acc = acc * 31u + (unsigned)clrsb_wrap_ll(0LL);
    acc = acc * 31u + (unsigned)clrsb_wrap_ll(-1LL);
    acc = acc * 31u + (unsigned)clrsb_wrap_ll((long long)k);
    return acc;
}

unsigned long long clrsb_sign_flips(int xi, long xl, long long xll)
{
    unsigned long long h = 1469598103934665603ULL;
    for (int step = 0; step < 16; step += 1)
    {
        h = (h ^ (unsigned long long)(unsigned)__builtin_clrsb(xi)) * 1099511628211ULL;
        h = (h ^ (unsigned long long)(unsigned)__builtin_clrsbl(xl)) * 1099511628211ULL;
        h = (h ^ (unsigned long long)(unsigned)__builtin_clrsbll(xll)) * 1099511628211ULL;
        xi = (step & 1) == 0 ? ~xi : (int)((unsigned)xi ^ 0x80000001u);
        xl = (step & 1) == 0 ? ~xl : (long)((unsigned long)xl ^ 0x8000000000000001UL);
        xll = (step & 1) == 0 ? ~xll : (long long)((unsigned long long)xll ^ 0x8000000000000001ULL);
        if (step == 5)
        {
            xi = 0;
            xl = 0L;
            xll = 0LL;
        }
        else if (step == 9)
        {
            xi = -1;
            xl = -1L;
            xll = -1LL;
        }
        else if (step == 12)
        {
            xi = INT_MIN;
            xl = LONG_MIN;
            xll = LLONG_MIN;
        }
    }
    return h;
}

enum ClrsbEnum
{
    CLRSB_E_NEG = -17,
    CLRSB_E_POS = 17,
};

struct ClrsbBits
{
    int s5 : 5;
    unsigned u7 : 7;
    long s40 : 40;
    unsigned long u33 : 33;
};

unsigned long long clrsb_conversions(
    signed char sc, unsigned char uc, short sh, unsigned short us, _Bool b, unsigned u, unsigned long ul,
    unsigned long long ull, float fl, double dbl, __int128 i128, int e_neg, int bf_a, unsigned bf_b, long bf_c,
    unsigned long bf_d)
{
    const enum ClrsbEnum ev = e_neg != 0 ? CLRSB_E_NEG : CLRSB_E_POS;
    const struct ClrsbBits bf = { bf_a, bf_b, bf_c, bf_d };
    unsigned long long h = 1469598103934665603ULL;
    h = (h ^ (unsigned)__builtin_clrsb(sc)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(sc)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(sc)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(uc)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(uc)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(uc)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(sh)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(sh)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(sh)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(us)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(us)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(us)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(b)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(b)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(b)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(ev)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(ev)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(ev)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(u)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(u)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(u)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(ul)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(ul)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(ul)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(ull)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(ull)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(ull)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(fl)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(fl)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(fl)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(dbl)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(dbl)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(dbl)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(i128)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(i128)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(i128)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(bf.s5)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(bf.s5)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(bf.s5)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb(bf.u7)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl(bf.s40)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll(bf.u33)) * 1099511628211ULL;
    return h;
}

int clrsb_effect_count;

static int clrsb_next_i(int x)
{
    clrsb_effect_count += 1;
    return x;
}

static long clrsb_next_l(long x)
{
    clrsb_effect_count += 1;
    return x;
}

static long long clrsb_next_ll(long long x)
{
    clrsb_effect_count += 1;
    return x;
}

int clrsb_result_types(int x, long lx, long long llx)
{
    clrsb_effect_count = 0;
    const int g0 = _Generic(__builtin_clrsb(clrsb_next_i(x)), int: 1, default: 0);
    const int g1 = _Generic(__builtin_clrsbl(clrsb_next_l(lx)), int: 1, default: 0);
    const int g2 = _Generic(__builtin_clrsbll(clrsb_next_ll(llx)), int: 1, default: 0);
    const int s0 = (int)sizeof(__builtin_clrsb(clrsb_next_i(x)));
    const int s1 = (int)sizeof(__builtin_clrsbl(clrsb_next_l(lx)));
    const int s2 = (int)sizeof(__builtin_clrsbll(clrsb_next_ll(llx)));
    __typeof__(__builtin_clrsb(x)) t0 = -1;
    __typeof__(__builtin_clrsbl(lx)) t1 = -2;
    __typeof__(__builtin_clrsbll(llx)) t2 = -3;
    const int signed_ok = (t0 < 0) + (t1 < 0) + (t2 < 0);
    const int arr_sz = (int)(sizeof(__typeof__(__builtin_clrsb(x))[3]) +
                             sizeof(__typeof__(__builtin_clrsbl(lx))[3]) +
                             sizeof(__typeof__(__builtin_clrsbll(llx))[3]));
    return (g0 << 0) | (g1 << 1) | (g2 << 2) | (signed_ok << 3) | ((s0 + s1 + s2) << 6) |
           (arr_sz << 12) | (clrsb_effect_count << 20);
}

int clrsb_single_eval(int x, long lx, long long llx)
{
    clrsb_effect_count = 0;
    volatile int vi = x;
    volatile long vl = lx;
    volatile long long vll = llx;
    int li = x;
    long ll = lx;
    long long lll = llx;
    const int r0 = __builtin_clrsb(clrsb_next_i(x));
    const int c0 = clrsb_effect_count;
    const int r1 = __builtin_clrsbl(clrsb_next_l(lx));
    const int c1 = clrsb_effect_count;
    const int r2 = __builtin_clrsbll(clrsb_next_ll(llx));
    const int c2 = clrsb_effect_count;
    const int r3 = __builtin_clrsb(++li);
    const int r4 = __builtin_clrsbl(++ll);
    const int r5 = __builtin_clrsbll(++lll);
    const int r6 = __builtin_clrsb(vi);
    const int r7 = __builtin_clrsbl(vl);
    const int r8 = __builtin_clrsbll(vll);
    int acc = r0 + r1 * 3 + r2 * 5 + r3 * 7 + r4 * 11 + r5 * 13 + r6 * 17 + r7 * 19 + r8 * 23;
    acc += (c0 == 1 ? 1000 : -1000) + (c1 == 2 ? 2000 : -2000) + (c2 == 3 ? 4000 : -4000);
    acc += (li == x + 1 ? 8000 : -8000) + (ll == lx + 1 ? 16000 : -16000) + (lll == llx + 1 ? 32000 : -32000);
    return acc;
}

unsigned long long clrsb_live_regs(int a, long b, long long c, long long* out)
{
    const unsigned long long ua = (unsigned long long)(long long)a;
    const unsigned long long ub = (unsigned long long)b;
    const unsigned long long uc = (unsigned long long)c;
    const unsigned long long deep =
        (ua | 1ULL) * ((ub | 2ULL) + ((uc | 3ULL) ^ ((ua | 4ULL) * ((ub | 5ULL) + ((uc | 6ULL) ^
        ((ua | 7ULL) * ((ub | 8ULL) + ((uc | 9ULL) ^ (unsigned long long)(unsigned)__builtin_clrsbll(c ^ b))))))))) +
        (unsigned long long)(unsigned)__builtin_clrsbl(b + (long)a) +
        (unsigned long long)(unsigned)__builtin_clrsb(a ^ (int)c);
    const unsigned long long assign =
        (unsigned long long)((out[0] = 7LL) ^ (long long)__builtin_clrsbll(c)) +
        (unsigned long long)((out[1] = 11LL) ^ (long long)__builtin_clrsbl(b)) +
        (unsigned long long)((out[2] = 13LL) ^ (long long)__builtin_clrsb(a));
    return deep ^ (assign * 1000003ULL);
}

typedef short ClrsbV4 __attribute__((vector_size(4)));
typedef int ClrsbV8 __attribute__((vector_size(8)));

unsigned long long clrsb_explicit_vector_casts(const short* p4, const int* p8)
{
    const ClrsbV4 v4 = { p4[0], p4[1] };
    const ClrsbV8 v8 = { p8[0], p8[1] };
    unsigned long long h = 1469598103934665603ULL;
    h = (h ^ (unsigned)__builtin_clrsb((int)v4)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb((unsigned)v4)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl((long)v8)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl((unsigned long)v8)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll((long long)v8)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll((unsigned long long)v8)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbl((int)v4)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsbll((int)v4)) * 1099511628211ULL;
    h = (h ^ (unsigned)__builtin_clrsb((long)v8)) * 1099511628211ULL;
    const int q0 = (int)sizeof(__builtin_clrsb((int)v4));
    const int q1 = _Generic(__builtin_clrsbl((long)v8), int: 1, default: 0);
    __typeof__(__builtin_clrsbll((long long)v8)) q2 = -1;
    h = (h ^ (unsigned)(q0 + (q1 << 4) + ((q2 < 0) << 5))) * 1099511628211ULL;
    return h;
}
