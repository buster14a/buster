// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The 18 fixed-signature signed and unsigned overflow builtins (#6898): exact signatures, _Bool result type,
// formal operand conversions, exact/void/enum/array/null pointer forms, single evaluation, aliasing, boundary
// wrap, constant-expression non-folding, and __has_builtin feature queries.

#if !__has_builtin(__builtin_sadd_overflow) || !__has_builtin(__builtin_saddl_overflow) || !__has_builtin(__builtin_saddll_overflow) || \
    !__has_builtin(__builtin_uadd_overflow) || !__has_builtin(__builtin_uaddl_overflow) || !__has_builtin(__builtin_uaddll_overflow) || \
    !__has_builtin(__builtin_ssub_overflow) || !__has_builtin(__builtin_ssubl_overflow) || !__has_builtin(__builtin_ssubll_overflow) || \
    !__has_builtin(__builtin_usub_overflow) || !__has_builtin(__builtin_usubl_overflow) || !__has_builtin(__builtin_usubll_overflow) || \
    !__has_builtin(__builtin_smul_overflow) || !__has_builtin(__builtin_smull_overflow) || !__has_builtin(__builtin_smulll_overflow) || \
    !__has_builtin(__builtin_umul_overflow) || !__has_builtin(__builtin_umull_overflow) || !__has_builtin(__builtin_umulll_overflow)
#error "missing typed overflow __has_builtin"
#endif

#if !__has_builtin(__builtin_add_overflow) || !__has_builtin(__builtin_sub_overflow) || !__has_builtin(__builtin_mul_overflow)
#error "missing generic overflow __has_builtin"
#endif

#if __has_builtin(__builtin_saddlll_overflow) || __has_builtin(__builtin_xadd_overflow) || \
    __has_builtin(__builtin_sdiv_overflow) || __has_builtin(__builtin_sadd_overflow2) || \
    __has_builtin(__builtin_sadd_overflo) || __has_builtin(__builtin_sadd_overflow_p)
#error "unexpected bogus overflow __has_builtin"
#endif

static int tovf_gi;
static long tovf_gl;
static long long tovf_gll;
static unsigned int tovf_gu;
static unsigned long tovf_gul;
static unsigned long long tovf_gull;

#define TOVF_ASSERT_SIG(fn, T, g)                                                                                   \
    _Static_assert(_Generic(__builtin_##fn##_overflow((T)1, (T)2, &(g)), _Bool: 1, default: 0), #fn " bool");       \
    _Static_assert(sizeof(__builtin_##fn##_overflow((T)1, (T)2, &(g))) == sizeof(_Bool), #fn " sizeof");            \
    _Static_assert(__builtin_constant_p(__builtin_##fn##_overflow((T)1, (T)2, &(g))) == 0, #fn " constant_p")

TOVF_ASSERT_SIG(sadd, int, tovf_gi);
TOVF_ASSERT_SIG(saddl, long, tovf_gl);
TOVF_ASSERT_SIG(saddll, long long, tovf_gll);
TOVF_ASSERT_SIG(uadd, unsigned int, tovf_gu);
TOVF_ASSERT_SIG(uaddl, unsigned long, tovf_gul);
TOVF_ASSERT_SIG(uaddll, unsigned long long, tovf_gull);
TOVF_ASSERT_SIG(ssub, int, tovf_gi);
TOVF_ASSERT_SIG(ssubl, long, tovf_gl);
TOVF_ASSERT_SIG(ssubll, long long, tovf_gll);
TOVF_ASSERT_SIG(usub, unsigned int, tovf_gu);
TOVF_ASSERT_SIG(usubl, unsigned long, tovf_gul);
TOVF_ASSERT_SIG(usubll, unsigned long long, tovf_gull);
TOVF_ASSERT_SIG(smul, int, tovf_gi);
TOVF_ASSERT_SIG(smull, long, tovf_gl);
TOVF_ASSERT_SIG(smulll, long long, tovf_gll);
TOVF_ASSERT_SIG(umul, unsigned int, tovf_gu);
TOVF_ASSERT_SIG(umull, unsigned long, tovf_gul);
TOVF_ASSERT_SIG(umulll, unsigned long long, tovf_gull);

_Static_assert(sizeof(__builtin_sadd_overflow(1, 2, 0)) == sizeof(_Bool), "null 0");
_Static_assert(sizeof(__builtin_sadd_overflow(1, 2, 1 - 1)) == sizeof(_Bool), "null 1-1");
_Static_assert(sizeof(__builtin_sadd_overflow(1, 2, (void*)0)) == sizeof(_Bool), "null void*");
_Static_assert(sizeof(__builtin_sadd_overflow(1.5, 2.5, &tovf_gi)) == sizeof(_Bool), "double args in sizeof");
_Static_assert(_Generic(0 ? __builtin_sadd_overflow(1, 2, &tovf_gi) : (_Bool)0, int: 1, default: 0), "ternary int");
_Static_assert(__builtin_choose_expr(1, 42, __builtin_sadd_overflow(1, 2, &tovf_gi)) == 42, "choose dead");

#define TOVF_FN(name, T)                                                                                            \
    static unsigned long long tovf_##name(long long x, long long y)                                                 \
    {                                                                                                               \
        volatile T a = (T)x;                                                                                        \
        volatile T b = (T)y;                                                                                        \
        T r1 = (T)0;                                                                                                \
        T r2 = (T)0;                                                                                                \
        unsigned long long h = (unsigned long long)__builtin_##name##_overflow(a, b, &r1);                          \
        h = h * 31ULL + (unsigned long long)r1;                                                                     \
        h = h * 31ULL + (h ^ (3ULL - (h + 5ULL * ((unsigned long long)a + (unsigned long long)__builtin_##name##_overflow(b, a, &r2) + h)))); \
        h = h * 31ULL + (unsigned long long)r2;                                                                     \
        if (__builtin_##name##_overflow(a, (T)3, &r2) || !__builtin_##name##_overflow((T)5, b, &r1))                \
        {                                                                                                           \
            h += 7ULL;                                                                                              \
        }                                                                                                           \
        return h * 31ULL + (unsigned long long)r2 * 3ULL + (unsigned long long)r1;                                  \
    }

TOVF_FN(sadd, int)
TOVF_FN(saddl, long)
TOVF_FN(saddll, long long)
TOVF_FN(uadd, unsigned int)
TOVF_FN(uaddl, unsigned long)
TOVF_FN(uaddll, unsigned long long)
TOVF_FN(ssub, int)
TOVF_FN(ssubl, long)
TOVF_FN(ssubll, long long)
TOVF_FN(usub, unsigned int)
TOVF_FN(usubl, unsigned long)
TOVF_FN(usubll, unsigned long long)
TOVF_FN(smul, int)
TOVF_FN(smull, long)
TOVF_FN(smulll, long long)
TOVF_FN(umul, unsigned int)
TOVF_FN(umull, unsigned long)
TOVF_FN(umulll, unsigned long long)

typedef unsigned long long TypedOverflowFn(long long x, long long y);

TypedOverflowFn* const typed_overflow_functions[18] = {
    tovf_sadd,
    tovf_saddl,
    tovf_saddll,
    tovf_uadd,
    tovf_uaddl,
    tovf_uaddll,
    tovf_ssub,
    tovf_ssubl,
    tovf_ssubll,
    tovf_usub,
    tovf_usubl,
    tovf_usubll,
    tovf_smul,
    tovf_smull,
    tovf_smulll,
    tovf_umul,
    tovf_umull,
    tovf_umulll,
};

const int typed_overflow_count = 18;

struct TovfBits
{
    int a : 5;
    unsigned int b : 6;
    _Bool c;
};

enum TovfSignedEnum
{
    TOVF_SE_NEG = -1,
    TOVF_SE_POS = 1,
};

enum TovfUnsignedEnum
{
    TOVF_UE_ZERO = 0,
    TOVF_UE_ONE = 1,
};

typedef long TovfLong;

unsigned long long typed_overflow_conversions(double d1, double d2, float f1, long double ld1, long long big1, unsigned int umax, int neg1)
{
    unsigned long long h = 0ULL;
    int ri = 0;
    unsigned int ru = 0U;
    long rl = 0L;
    unsigned long rul = 0UL;

    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(d1, d2, &ri);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(f1, ld1, &ri);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(big1, 2LL, &ri);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(umax, 1U, &ri);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;
    h = h * 31ULL + (unsigned long long)__builtin_uadd_overflow(neg1, 1, &ru);
    h = h * 31ULL + (unsigned long long)ru;
    h = h * 31ULL + (unsigned long long)__builtin_uaddl_overflow(neg1, 1, &rul);
    h = h * 31ULL + (unsigned long long)rul;
    h = h * 31ULL + (unsigned long long)__builtin_saddl_overflow(umax, 1U, &rl);
    h = h * 31ULL + (unsigned long long)rl;

    struct TovfBits bf = { -16, 63U, 1 };
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(bf.a, bf.b, &ri);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;
    h = h * 31ULL + (unsigned long long)__builtin_uadd_overflow(bf.c, bf.b, &ru);
    h = h * 31ULL + (unsigned long long)ru;

    int arr[2] = { 99, 88 };
    void* const vp = &arr[1];
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(2147483647, 1, vp);
    h = h * 31ULL + (unsigned long long)(unsigned int)arr[1];
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(40, 2, arr);
    h = h * 31ULL + (unsigned long long)(unsigned int)arr[0];

    int* const cp = &ri;
    int* restrict rp = &ri;
    int* volatile vptr = &ri;
    _Atomic int ax = 2147483647;
    _Atomic (int*) ap = &ri;
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(ax, 1, cp);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;
    h = h * 31ULL + (unsigned long long)__builtin_ssub_overflow(100, 58, rp);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;
    h = h * 31ULL + (unsigned long long)__builtin_smul_overflow(6, 7, vptr);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(10, 20, ap);
    h = h * 31ULL + (unsigned long long)(unsigned int)ri;

    TovfLong tl = 0L;
    h = h * 31ULL + (unsigned long long)__builtin_saddl_overflow(9223372036854775807L, 1L, &tl);
    h = h * 31ULL + (unsigned long long)tl;

    enum TovfSignedEnum se = TOVF_SE_NEG;
    enum TovfUnsignedEnum ue = TOVF_UE_ZERO;
    h = h * 31ULL + (unsigned long long)__builtin_sadd_overflow(10, 5, &se);
    h = h * 31ULL + (unsigned long long)(unsigned int)se;
    h = h * 31ULL + (unsigned long long)__builtin_uadd_overflow(10U, 5U, &ue);
    h = h * 31ULL + (unsigned long long)(unsigned int)ue;

    if (0)
    {
        (void)__builtin_sadd_overflow(1, 2, 0);
        (void)__builtin_sadd_overflow(1, 2, 1 - 1);
        (void)__builtin_sadd_overflow(1, 2, (void*)0);
    }

    h = h * 31ULL + (unsigned long long)__builtin_constant_p(__builtin_sadd_overflow(1, 2, &ri));
    return h;
}

static int tovf_calls_a;
static int tovf_calls_b;
static int tovf_calls_p;

static int tovf_arg_a(int v)
{
    tovf_calls_a += 1;
    return v;
}

static int tovf_arg_b(int v)
{
    tovf_calls_b += 1;
    return v;
}

static int* tovf_arg_p(int* p)
{
    tovf_calls_p += 1;
    return p;
}

unsigned long long typed_overflow_single_eval(void)
{
    tovf_calls_a = 0;
    tovf_calls_b = 0;
    tovf_calls_p = 0;
    int slots[4] = { 0, 0, 0, 0 };
    int idx = 0;
    const _Bool ov1 = __builtin_sadd_overflow(tovf_arg_a(2147483647), tovf_arg_b(1), tovf_arg_p(&slots[idx++]));
    int x = 2147483647;
    const _Bool ov2 = __builtin_sadd_overflow(x, 1, &x);
    int z = 2147483647;
    const _Bool ov3 = __builtin_sadd_overflow(z, z, &z);
    long long y = 1LL << 62;
    const _Bool ov4 = __builtin_smulll_overflow(y, 4LL, &y);

    unsigned long long h = (unsigned long long)ov1;
    h = h * 31ULL + (unsigned long long)tovf_calls_a;
    h = h * 31ULL + (unsigned long long)tovf_calls_b;
    h = h * 31ULL + (unsigned long long)tovf_calls_p;
    h = h * 31ULL + (unsigned long long)idx;
    h = h * 31ULL + (unsigned long long)(unsigned int)slots[0];
    h = h * 31ULL + (unsigned long long)ov2;
    h = h * 31ULL + (unsigned long long)(unsigned int)x;
    h = h * 31ULL + (unsigned long long)ov3;
    h = h * 31ULL + (unsigned long long)(unsigned int)z;
    h = h * 31ULL + (unsigned long long)ov4;
    h = h * 31ULL + (unsigned long long)y;
    return h;
}
