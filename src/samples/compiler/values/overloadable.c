// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runtime value checks for __attribute__((overloadable)) and __attribute__((unavailable)) (#6927):
// C conversion ranking, qualification adjustment, promotions, complex/pointer/ellipsis tiers, parenthesized and
// address-of callees, unevaluated sizeof/__typeof__/_Generic, function-pointer initialization, block-scope
// shadowing, visibility order, unmarked overload, custom __asm__ labels, and static always_inline dispatch.

enum ov_en
{
    OV_EN_NEG = -1,
    OV_EN_POS = 1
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

int (*ov_gfp1)(int) = ov_unmarked;
int (*ov_gfp2)(double) = &ov_unmarked;

int ov_test_global_ptrs(void)
{
    return ov_gfp1(5) + ov_gfp2(6.0);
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
