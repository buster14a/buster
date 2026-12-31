// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Native differential for reduce.c (#6126 S2): each _Reduce under _Gang(16) against docs/spmd.md's scalar tree.
// Build reduce.c with buster-opt at each -O using -march=x86-64-v4 -ffp-contract=off; build this with clang
// -ffp-contract=off and link reduce.o -lm. For a serial clang oracle define _Foreach=for, _Gang(x)= and
// _Reduce(...)= when compiling reduce.c; cancellation must then fail, and a serial result is never the tree's.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define BUSTER_TEST_MAX 4099
#define BUSTER_LANES 16
extern float spmd_sum_f(const float* a, int n, float init);
extern double spmd_sum_d(const double* a, int n, double init);
extern float spmd_sub_f(const float* a, int n, float init);
extern double spmd_sub_d(const double* a, int n, double init);
extern float spmd_prod_f(const float* a, int n, float init);
extern double spmd_prod_d(const double* a, int n, double init);
extern float spmd_cond_f(const float* a, const unsigned char* use, int n, float init);
extern double spmd_cond_d(const double* a, const unsigned char* use, int n, double init);
static int checks;
static int fails;
#define BUSTER_BITS_TO(prefix, T, U) \
static U prefix##_to(T value) \
{ \
    U bits; \
    memcpy(&bits, &value, sizeof(bits)); \
    return bits; \
}
BUSTER_BITS_TO(f, float, uint32_t)
BUSTER_BITS_TO(d, double, uint64_t)
// The order of docs/spmd.md: op 0 is +=, op 1 is -=, op 2 is *=; NULL use is unconditional.
#define BUSTER_TREE(name, T, one, neg_zero) \
static T name(const T* a, const unsigned char* use, int n, T init, int op) \
{ \
    T lane[BUSTER_LANES]; \
    for (int j = 0; j < BUSTER_LANES; ++j) \
    { \
        lane[j] = op == 2 ? one : neg_zero; \
    } \
    for (int i = 0; i < n; ++i) \
    { \
        if (use == 0 || use[i] != 0) \
        { \
            const int j = i % BUSTER_LANES; \
            const T term = op == 1 ? -a[i] : a[i]; \
            if (op == 2) \
            { \
                lane[j] = lane[j] * term; \
            } \
            else \
            { \
                lane[j] = lane[j] + term; \
            } \
        } \
    } \
    for (int h = BUSTER_LANES / 2; h > 0; h /= 2) \
    { \
        for (int r = 0; r < h; ++r) \
        { \
            lane[r] = op == 2 ? lane[r] * lane[r + h] : lane[r] + lane[r + h]; \
        } \
    } \
    T result = init; \
    if (n > 0) \
    { \
        result = op == 2 ? result * lane[0] : result + lane[0]; \
    } \
    return result; \
}
BUSTER_TREE(tree_f, float, 1.0f, -0.0f)
BUSTER_TREE(tree_d, double, 1.0, -0.0)
static void check_bits(const char* tag, const char* op, int n, int is_double, uint64_t got, uint64_t want)
{
    const uint64_t mag_mask = is_double ? UINT64_C(0x7fffffffffffffff) : UINT64_C(0x7fffffff);
    const uint64_t inf_bits = is_double ? UINT64_C(0x7ff0000000000000) : UINT64_C(0x7f800000);
    const int got_nan = (got & mag_mask) > inf_bits;
    const int want_nan = (want & mag_mask) > inf_bits;
    checks += 1;
    if (got_nan != want_nan || (!got_nan && got != want))
    {
        fails += 1;
        printf("FAIL %s %s n=%d got=0x%016llx want=0x%016llx\n", tag, op, n, (unsigned long long)got, (unsigned long long)want);
    }
}
static void test_f(const char* tag, const float* a, const unsigned char* use, int n, float sum0, float prod0)
{
    check_bits(tag, "sum_f", n, 0, f_to(spmd_sum_f(a, n, sum0)), f_to(tree_f(a, 0, n, sum0, 0)));
    check_bits(tag, "sub_f", n, 0, f_to(spmd_sub_f(a, n, sum0)), f_to(tree_f(a, 0, n, sum0, 1)));
    check_bits(tag, "prod_f", n, 0, f_to(spmd_prod_f(a, n, prod0)), f_to(tree_f(a, 0, n, prod0, 2)));
    check_bits(tag, "cond_f", n, 0, f_to(spmd_cond_f(a, use, n, sum0)), f_to(tree_f(a, use, n, sum0, 0)));
}
static void test_d(const char* tag, const double* a, const unsigned char* use, int n, double sum0, double prod0)
{
    check_bits(tag, "sum_d", n, 1, d_to(spmd_sum_d(a, n, sum0)), d_to(tree_d(a, 0, n, sum0, 0)));
    check_bits(tag, "sub_d", n, 1, d_to(spmd_sub_d(a, n, sum0)), d_to(tree_d(a, 0, n, sum0, 1)));
    check_bits(tag, "prod_d", n, 1, d_to(spmd_prod_d(a, n, prod0)), d_to(tree_d(a, 0, n, prod0, 2)));
    check_bits(tag, "cond_d", n, 1, d_to(spmd_cond_d(a, use, n, sum0)), d_to(tree_d(a, use, n, sum0, 0)));
}
static void prepare(float* fa, double* da, unsigned char* use, int n, int seed)
{
    for (int i = 0; i < n; ++i)
    {
        const int kf = (i * 37 + seed * 11) % 41 - 20;
        const int kd = (i * 53 + seed * 7) % 41 - 20;
        const float mf = 1.0f + (float)kf * 0.0031f;
        const double md = 1.0 + (double)kd * 0.0031;
        fa[i] = ((i * 5 + seed) & 1) ? -mf : mf;
        da[i] = ((i * 3 + seed) & 1) ? -md : md;
        use[i] = (unsigned char)(((i * 7 + seed * 3) % 5) != 0);
    }
}
int main(void)
{
    static float fa[BUSTER_TEST_MAX];
    static double da[BUSTER_TEST_MAX];
    static unsigned char use[BUSTER_TEST_MAX];
    for (int n = 0; n <= 33; ++n)
    {
        prepare(fa, da, use, n, n + 1);
        test_f("length", fa, use, n, (n & 1) ? 1.5f : -0.0f, (n & 1) ? 2.0f : -0.0f);
        test_d("length", da, use, n, (n & 1) ? 1.5 : -0.0, (n & 1) ? 2.0 : -0.0);
    }
    const int longer[] = { 64, 129, 1000, 4099 };
    for (int k = 0; k < 4; ++k)
    {
        prepare(fa, da, use, longer[k], longer[k] + 3);
        test_f("long", fa, use, longer[k], 1.5f, 2.0f);
        test_d("long", da, use, longer[k], 1.5, 2.0);
    }
    memset(use, 0, sizeof(use));
    test_f("no-term", fa, use, 20, -0.0f, 2.0f);
    test_d("no-term", da, use, 20, -0.0, 2.0);
    memset(use, 1, sizeof(use));
    static const float cancel_f[18] = { [0] = 1e8f, [1] = 1.0f, [16] = -1e8f };
    static const double cancel_d[18] = { [0] = 1e16, [1] = 1.0, [16] = -1e16 };
    test_f("cancel", cancel_f, use, 18, 0.0f, 0.0f);
    test_d("cancel", cancel_d, use, 18, 0.0, 0.0);
    static const float prod_f[18] = { 1e20f, 1e20f, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1e-20f, 1e-20f };
    static const double prod_d[18] = { 1e200, 1e200, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1e-200, 1e-200 };
    test_f("prod-order", prod_f, use, 18, 0.0f, 1.0f);
    test_d("prod-order", prod_d, use, 18, 0.0, 1.0);
    for (int i = 0; i < 20; ++i)
    {
        fa[i] = -0.0f;
        da[i] = -0.0;
    }
    test_f("negzero", fa, use, 20, -0.0f, -0.0f);
    test_d("negzero", da, use, 20, -0.0, -0.0);
    for (int i = 0; i < 33; ++i)
    {
        fa[i] = (i % 3 == 0) ? 0x1p-149f : (i % 3 == 1) ? -0x1p-149f : 0x1.fffffcp-127f;
        da[i] = (i % 3 == 0) ? 0x1p-1074 : (i % 3 == 1) ? -0x1p-1074 : 0x1.ffffffffffffep-1023;
    }
    test_f("subnormal", fa, use, 33, 0.0f, 1.0f);
    test_d("subnormal", da, use, 33, 0.0, 1.0);
    static const float special_f[4] = { INFINITY, -INFINITY, NAN, 0.0f };
    static const double special_d[4] = { INFINITY, -INFINITY, NAN, 0.0 };
    test_f("special", special_f, use, 4, 1.0f, 2.0f);
    test_d("special", special_d, use, 4, 1.0, 2.0);
    static const float inf_f[2] = { INFINITY, 2.0f };
    static const double inf_d[2] = { INFINITY, 2.0 };
    test_f("infinity", inf_f, use, 2, 1.5f, 2.0f);
    test_d("infinity", inf_d, use, 2, 1.5, 2.0);
    printf("%d checks, %d failures\n", checks, fails);
    return fails != 0;
}
