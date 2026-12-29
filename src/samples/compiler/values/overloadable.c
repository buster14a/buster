// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runtime value checks for __attribute__((overloadable)) and __attribute__((unavailable)) (#6927):
// visibility before any overloadable declaration, C conversion ranking, qualification adjustment, promotions,
// complex/pointer/ellipsis tiers, >64 viable candidates, >32 arguments, enumerator 0 as null pointer constant,
// parenthesized and address-of callees, unevaluated sizeof/__typeof__/_Generic, target-type resolution for f and &f
// across assignments/arguments/return/casts/arrays/structs/unions/compound literals/static locals, block-scope
// shadowing, visibility order, unmarked overload, custom __asm__ labels, and static always_inline dispatch.

// Captured before any __attribute__((overloadable)) exists in the translation unit (cand_count == 0).
int ov_early_fn(int x) { return x + 10; }
static inline int ov_early_call_inl(void) { return ov_early_fn(2.5); }
static __attribute__((always_inline)) int ov_early_call_ai(void) { return ov_early_fn(2.5); }
int ov_early_fn(double x) __attribute__((overloadable)) { return (int)x + 500; }

int ov_test_early_vis(void)
{
    return ov_early_call_inl() + ov_early_call_ai() + ov_early_fn(2.5);
}

enum ov_en
{
    OV_EN_NEG = -1,
    OV_EN_POS = 1
};

enum ov_zero
{
    OV_Z0 = 0,
    OV_Z1 = 1
};

static int __attribute__((overloadable)) pick_num(int x) { return 100 + x; }
static int __attribute__((overloadable)) pick_num(long x) { return 200 + (int)x; }
static int __attribute__((overloadable)) pick_num(float x) { return 250 + (int)x; }
static int __attribute__((overloadable)) pick_num(double x) { return 300 + (int)x; }
static int __attribute__((overloadable)) pick_num(long double x) { return 400 + (int)x; }
static int __attribute__((overloadable)) pick_num(double _Complex x) { return 500 + (int)__real__ x; }

static int __attribute__((overloadable)) pick_flt(int x) { return 600 + x; }
static int __attribute__((overloadable)) pick_flt(double x) { return 700 + (int)x; }

static int __attribute__((overloadable)) pick_ptr(int* p) { return 10 + *p; }
static int __attribute__((overloadable)) pick_ptr(const int* p) { return 20 + *p; }
static int __attribute__((overloadable)) pick_ptr(void* p) { return p != 0 ? 30 : 31; }
static int __attribute__((overloadable)) pick_ptr(const void* p) { return p != 0 ? 40 : 41; }
static int __attribute__((overloadable)) pick_ptr(...) { return 50; }

static int __attribute__((overloadable)) pick_cptr(int* p) { return 60 + *p; }
static int __attribute__((overloadable)) pick_cptr(_Bool b) { return b ? 61 : 62; }

static int __attribute__((overloadable)) pick_vp(int* p) { return 70 + *p; }
static int __attribute__((overloadable)) pick_vp(...) { return 71; }

static int __attribute__((overloadable)) pick_ml(const int* const* p) { return 80 + **p; }
static int __attribute__((overloadable)) pick_ml(...) { return 81; }

static int __attribute__((overloadable)) pick_ml_bad(const int** p) { return 90 + **p; }
static int __attribute__((overloadable)) pick_ml_bad(...) { return 91; }

static int __attribute__((overloadable, unavailable)) pick_unavail(int x);
static int __attribute__((overloadable)) pick_unavail(double x) { return 1000 + (int)x; }

static __attribute__((always_inline, overloadable)) int pick_inl(int x) { return x * 3; }
static __attribute__((always_inline, overloadable)) int pick_inl(double x) { return (int)(x * 5.0); }

int ov_unmarked(int x) { return x + 11; }
int ov_unmarked(double x) __attribute__((overloadable)) { return (int)x + 22; }

int ov_renamed(int x) __attribute__((overloadable)) __asm__("ov_renamed_i");
int ov_renamed(int x) __attribute__((overloadable)) { return x + 33; }
int ov_renamed(double x) __attribute__((overloadable)) { return (int)x + 44; }

static int ov_vis_fn(int x) __attribute__((overloadable)) { return 1000 + x; }
int ov_vis_before(void) { return ov_vis_fn(2.5); }
static int ov_vis_fn(double x) __attribute__((overloadable)) { return 2000 + (int)x; }
int ov_vis_after(void) { return ov_vis_fn(2.5); }

// >64 viable candidates (review #1): must not drop candidates past 64.
#define OV_M_ONE(n) \
    struct ov_m##n { int x; }; \
    static int ov_many(struct ov_m##n* p) __attribute__((overloadable)) { (void)p; return 100 + (n); }
#define OV_M_TEN(t) \
    OV_M_ONE(t##0) OV_M_ONE(t##1) OV_M_ONE(t##2) OV_M_ONE(t##3) OV_M_ONE(t##4) \
    OV_M_ONE(t##5) OV_M_ONE(t##6) OV_M_ONE(t##7) OV_M_ONE(t##8) OV_M_ONE(t##9)

static int ov_many(void* p) __attribute__((overloadable)) { (void)p; return 1; }
OV_M_TEN(1)
OV_M_TEN(2)
OV_M_TEN(3)
OV_M_TEN(4)
OV_M_TEN(5)
OV_M_TEN(6)
OV_M_TEN(7)
static int ov_many(long* p) __attribute__((overloadable)) { return 900 + (int)*p; }
static int ov_many(int x) __attribute__((overloadable)) { return 800 + x; }

int ov_test_many_cands(void)
{
    long lv = 5;
    void* vp = &lv;
    struct ov_m79 s79 = { 0 };
    return ov_many(&lv) + ov_many(vp) + ov_many(&s79) + ov_many(0);
}

// >32 arguments (review #2): all arguments compared, including incompatible pointers past arg 32.
#define OV_P10(p) int p##0, int p##1, int p##2, int p##3, int p##4, int p##5, int p##6, int p##7, int p##8, int p##9
#define OV_P40 OV_P10(a), OV_P10(b), OV_P10(c), OV_P10(d)
#define OV_A10 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
#define OV_A40 OV_A10, OV_A10, OV_A10, OV_A10

static int ov_a42(OV_P40, int x, int y) __attribute__((overloadable))
{
    return a0 + d9 + x * 10 + y;
}
static int ov_a42(OV_P40, double x, int y) __attribute__((overloadable))
{
    return a0 + d9 + (int)(x * 100.0) + y;
}
static int ov_a42p(OV_P40, int* x, int y) __attribute__((overloadable))
{
    return a0 + *x + y;
}
static int ov_a42p(OV_P40, void* x, int y) __attribute__((overloadable))
{
    (void)x;
    return 500 + a0 + y;
}

int ov_test_many_args(void)
{
    int iv = 7;
    long lv = 9;
    return ov_a42(OV_A40, 3, 4) + ov_a42(OV_A40, 3.5, 4) + ov_a42p(OV_A40, &iv, 2) + ov_a42p(OV_A40, &lv, 2);
}

// Enumerator 0 as null pointer constant (review #5).
static int ov_zptr(int* p) __attribute__((overloadable)) { return p == 0 ? 111 : 222; }
static int ov_zptr(...) __attribute__((overloadable)) { return 333; }
static int ov_zint(int x) __attribute__((overloadable)) { return 400 + x; }
static int ov_zint(int* p) __attribute__((overloadable)) { return p == 0 ? 500 : 600; }

int ov_test_enum_zero(void)
{
    enum ov_zero rt = OV_Z0;
    return ov_zptr(OV_Z0) + ov_zptr(OV_Z1) + ov_zptr(rt) + ov_zint(OV_Z0);
}

// Target-type resolution for f and &f in all C contexts (review #3 & #4).
static int ov_stat(int x) __attribute__((overloadable)) { return x + 61; }
static int ov_stat(double x) __attribute__((overloadable)) { return (int)x + 72; }
static int ov_single(int x) __attribute__((overloadable)) { return x + 83; }
long long ov_ll(int x) __attribute__((overloadable)) { return (long long)x + 300; }
long long ov_ll(double x) __attribute__((overloadable)) { return (long long)x + 400; }

struct ov_pair
{
    int (*fi)(int);
    int (*fd)(double);
};

union ov_ufn
{
    int (*fi)(int);
    int (*fd)(double);
};

int (*ov_gfp1)(int) = ov_unmarked;
int (*ov_gfp2)(double) = &ov_unmarked;
int (*ov_g_arr[])(int) = { ov_unmarked, &ov_unmarked, (ov_unmarked), (&ov_unmarked), &(ov_unmarked) };
struct ov_pair ov_g_st = { ov_unmarked, &ov_unmarked };
union ov_ufn ov_g_un = { .fd = ov_unmarked };
struct ov_pair* ov_g_cl = &(struct ov_pair){ &ov_unmarked, ov_unmarked };

static int ov_take_d(int (*fp)(double)) { return fp(2.0); }
static int ov_take_pair(int a, int (*f1)(int), int (*f2)(double)) { return a + f1(3) + f2(4.0); }
static int ov_take_var(int (*fp)(double), ...) { return fp(5.0); }
static __attribute__((always_inline)) int ov_take_ai(int (*fp)(double)) { return fp(6.0); }
static int (*ov_ret_i_from_d(int (*fp)(double)))(int) { (void)fp; return ov_unmarked; }
static int (*ov_ret_d(void))(double) { return ov_unmarked; }
static int (*ov_ret_d_amp(void))(double) { return &ov_unmarked; }
static long long (*ov_ret_ll(void))(double) { return ov_ll; }

int ov_test_addr_contexts(int k)
{
    int (*p)(int) = 0;
    int (*q)(double) = 0;
    p = ov_unmarked;
    q = &ov_unmarked;
    int sum = p(1) + q(2.0);

    int (*p2)(int) = 0;
    p2 = p = ov_unmarked;
    sum += p2(3);

    p = (q = ov_unmarked, (int (*)(int))ov_unmarked);
    sum += p(4) + q(5.0);

    struct ov_pair st = { 0, 0 };
    struct ov_pair* sp = &st;
    st.fi = ov_unmarked;
    sp->fd = &ov_unmarked;
    sum += st.fi(6) + sp->fd(7.0);

    int (*arr[2])(int);
    arr[0] = ov_unmarked;
    arr[1] = &ov_unmarked;
    int (**pp)(int) = &arr[0];
    *pp = ov_unmarked;
    sum += arr[0](8) + arr[1](9);

    int (*larr[])(int) = { ov_unmarked, &ov_unmarked };
    struct ov_pair lst = { .fi = &ov_unmarked, .fd = ov_unmarked };
    union ov_ufn lun = { .fd = &ov_unmarked };
    struct ov_pair lcl = (struct ov_pair){ ov_unmarked, &ov_unmarked };
    sum += larr[0](1) + larr[1](2) + lst.fi(3) + lst.fd(4.0) + lun.fd(5.0) + lcl.fi(6) + lcl.fd(7.0);
    sum += ((struct ov_pair){ &ov_unmarked, ov_unmarked }).fd(8.0);

    int (*indirect)(int (*)(double)) = ov_take_d;
    sum += ov_take_d(ov_unmarked) + ov_take_d(&ov_unmarked) + ov_take_pair(1, ov_unmarked, &ov_unmarked);
    sum += ov_take_var(ov_unmarked, 1) + ov_take_ai(ov_unmarked) + indirect(ov_unmarked) + (*indirect)(&ov_unmarked);

    // Argument target is parameter's type (int(*)(double)), not outer p's type (int(*)(int)).
    int (*nested)(int) = ov_ret_i_from_d(ov_unmarked);
    sum += nested(10);

    sum += ov_ret_d()(1.0) + ov_ret_d_amp()(2.0) + (int)ov_ret_ll()(3.0);

    void* vp = (void*)(int (*)(double))ov_unmarked;
    sum += ((int (*)(double))ov_unmarked)(4.0) + ((int (*)(double))&ov_unmarked)(5.0) + (vp != 0 ? 1 : 0);
    sum += (int)sizeof((int (*)(double))ov_unmarked) + _Generic((int (*)(double))ov_unmarked, int (*)(double): 100, default: 0);

    static int (*sp1)(double) = ov_unmarked;
    static int (*sp2)(int) = &ov_stat;
    static int (*sarr[])(int) = { ov_unmarked, &ov_stat };
    static struct ov_pair sst = { ov_stat, &ov_unmarked };
    sum += sp1(1.0) + sp2(2) + sarr[0](3) + sarr[1](4) + sst.fi(5) + sst.fd(6.0);

    // Single-overload function in ?: and , stays accepted as in clang.
    int (*s1)(int) = k ? ov_single : &ov_single;
    int (*s2)(int) = (0, ov_single);
    sum += s1(1) + s2(2);
    return sum;
}

int ov_test_conversions(void)
{
    short sh = 3;
    float fl = 4.0f;
    float _Complex fc = 5.0f;
    enum ov_en en = OV_EN_POS;
    int v = 7;
    const int cv = 8;
    void* vp = &v;
    const void* cvp = &cv;
    int* ip = &v;
    int** ipp = &ip;
    int sum = 0;
    sum += pick_num(sh);
    sum += pick_num(en);
    sum += pick_num(2L);
    sum += pick_num(fl);
    sum += pick_flt(fl);
    sum += pick_num(6.0L);
    sum += pick_num(fc);
    sum += pick_ptr(&v);
    sum += pick_ptr(&cv);
    sum += pick_ptr(vp);
    sum += pick_ptr(cvp);
    sum += pick_ptr((double*)0);
    sum += pick_cptr(vp);
    sum += pick_vp(vp);
    sum += pick_vp(&cv);
    sum += pick_ml(ipp);
    sum += pick_ml_bad(ipp);
    sum += pick_unavail(3.0);
    return sum;
}

int ov_test_places(void)
{
    int a = (pick_num)(5);
    int b = (&pick_num)(6.0);
    int c = (int)sizeof(pick_flt(1.0f));
    __typeof__(pick_inl(2.0)) d = pick_inl(4) + pick_inl(2.0);
    int e = _Generic(pick_num(1), int: 10, default: 20);
    int (*fp1)(int) = ov_unmarked;
    int (*fp2)(double) = &ov_unmarked;
    int g = fp1(1) + fp2(2.0) + ov_renamed(3) + ov_renamed(4.0);
    return a + b + c + d + e + g;
}

int ov_test_global_ptrs(void)
{
    return ov_gfp1(5) + ov_gfp2(6.0) + ov_g_arr[0](1) + ov_g_arr[1](2) + ov_g_arr[2](3) +
           ov_g_arr[3](4) + ov_g_arr[4](5) + ov_g_st.fi(1) + ov_g_st.fd(2.0) + ov_g_un.fd(3.0) +
           ov_g_cl->fi(4) + ov_g_cl->fd(5.0);
}

int ov_block_outer(int x) __attribute__((overloadable)) { return x + 100; }
int ov_block_outer(double x) __attribute__((overloadable)) { return (int)x + 200; }

int ov_test_block_scope(void)
{
    int r = 0;
    {
        int ov_block_outer(int x) __attribute__((overloadable));
        r += ov_block_outer(3.5);
    }
    r += ov_block_outer(3.5);
    return r;
}

// Deeply nested overloaded calls (review #1: linear time, no exponential re-walking).
static double ov_nest1(double x) __attribute__((overloadable)) { return x + 1.0; }
static int ov_nest1(int x) __attribute__((overloadable)) { return x + 10; }
#define OV_N5(x) ov_nest1(ov_nest1(ov_nest1(ov_nest1(ov_nest1(x)))))
#define OV_N25(x) OV_N5(OV_N5(OV_N5(OV_N5(OV_N5(x)))))
#define OV_N100(x) OV_N25(OV_N25(OV_N25(OV_N25(x))))

int ov_test_nest_100(void)
{
    return (int)OV_N100(1.0) + OV_N100(1);
}

static int ov_nest2(int a, int b) __attribute__((overloadable)) { return a + b; }
static double ov_nest2(double a, double b) __attribute__((overloadable)) { return a + b + 0.5; }
static int ov_nest2(int a) __attribute__((overloadable)) { return a + 1; }
static double ov_nest2(double a) __attribute__((overloadable)) { return a + 0.25; }
#define OV_B1(x) ov_nest2(x, ov_nest2(2))
#define OV_B3(x) OV_B1(OV_B1(OV_B1(x)))
#define OV_B9(x) OV_B3(OV_B3(OV_B3(x)))
#define OV_B18(x) OV_B9(OV_B9(x))

int ov_test_nest_bin18(void)
{
    return OV_B18(ov_nest2(2));
}

// Overloads in different sections and unmarked sectioned function joined later (#5792 / #6965).
__attribute__((overloadable, section(".text.ov_s1")))
int ov_sec_fn(int x) { return x + 10; }
__attribute__((overloadable, section(".text.ov_s2")))
int ov_sec_fn(double x) { return (int)x + 20; }
int ov_sec_fn(long x) __attribute__((overloadable, section(".text.ov_s3"))) { return (int)x + 30; }

__attribute__((section(".text.ov_unm_s1")))
int ov_sec_unm(int x) { return x + 100; }
static __attribute__((always_inline)) int ov_sec_ai_before(double x) { return ov_sec_unm(x); }
__attribute__((section(".text.ov_unm_s2")))
int ov_sec_unm(double x) __attribute__((overloadable)) { return (int)x + 200; }
static __attribute__((always_inline)) int ov_sec_ai_after(int x, double y) { return ov_sec_unm(x) + ov_sec_unm(y); }

int ov_test_sections(void)
{
    return ov_sec_fn(1) + ov_sec_fn(2.0) + ov_sec_fn(3L) +
           ov_sec_unm(4) + ov_sec_unm(5.0) + ov_sec_ai_before(6.5) + ov_sec_ai_after(7, 8.0);
}
