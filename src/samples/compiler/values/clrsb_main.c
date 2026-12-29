// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls clrsb.c's functions across all bit positions, endpoints, sign transitions, conversions and live-register
// expressions; the values and opt suites compare output against clang.
#include <limits.h>
#include <stdio.h>

extern const int clrsb_init_vals[];
extern const int clrsb_init_count;
extern int clrsb_feature_queries(void);
extern int clrsb_i(int x);
extern int clrsb_l(long x);
extern int clrsb_ll(long long x);
extern unsigned clrsb_fold_direct(void);
extern unsigned clrsb_fold_inlined(int k);
extern unsigned long long clrsb_sign_flips(int xi, long xl, long long xll);
extern unsigned long long clrsb_conversions(
    signed char sc, unsigned char uc, short sh, unsigned short us, _Bool b, unsigned u, unsigned long ul,
    unsigned long long ull, float fl, double dbl, __int128 i128, int e_neg, int bf_a, unsigned bf_b, long bf_c,
    unsigned long bf_d);
extern int clrsb_result_types(int x, long lx, long long llx);
extern int clrsb_single_eval(int x, long lx, long long llx);
extern unsigned long long clrsb_live_regs(int a, long b, long long c, long long* out);
extern unsigned long long clrsb_explicit_vector_casts(const short* p4, const int* p8);

int main(void)
{
    printf("feat=%d init_n=%d\n", clrsb_feature_queries(), clrsb_init_count);
    for (int i = 0; i < clrsb_init_count; i += 1)
    {
        printf("%d%c", clrsb_init_vals[i], i + 1 == clrsb_init_count ? '\n' : ' ');
    }

    const int i_edges[] = { 0, -1, 1, -2, INT_MAX, INT_MIN, INT_MAX - 1, INT_MIN + 1 };
    for (int i = 0; i < (int)(sizeof(i_edges) / sizeof(i_edges[0])); i += 1)
    {
        printf("%d%c", clrsb_i(i_edges[i]), i + 1 == (int)(sizeof(i_edges) / sizeof(i_edges[0])) ? '\n' : ' ');
    }
    for (int k = 0; k < 31; k += 1)
    {
        const int bit = (int)(1u << k);
        printf("%d %d %d %d %d\n", clrsb_i(bit), clrsb_i(-bit), clrsb_i(~bit), clrsb_i(bit - 1), clrsb_i(-bit - 1));
    }

    const long l_edges[] = { 0L, -1L, 1L, -2L, LONG_MAX, LONG_MIN, LONG_MAX - 1L, LONG_MIN + 1L };
    for (int i = 0; i < (int)(sizeof(l_edges) / sizeof(l_edges[0])); i += 1)
    {
        printf("%d%c", clrsb_l(l_edges[i]), i + 1 == (int)(sizeof(l_edges) / sizeof(l_edges[0])) ? '\n' : ' ');
    }
    unsigned long long l_hash = 1469598103934665603ULL;
    unsigned long long ll_hash = 1469598103934665603ULL;
    for (int k = 0; k < 63; k += 1)
    {
        const long lbit = (long)(1UL << k);
        const long long llbit = (long long)(1ULL << k);
        const int lvals[5] = { clrsb_l(lbit), clrsb_l(-lbit), clrsb_l(~lbit), clrsb_l(lbit - 1L), clrsb_l(-lbit - 1L) };
        const int llvals[5] = { clrsb_ll(llbit), clrsb_ll(-llbit), clrsb_ll(~llbit), clrsb_ll(llbit - 1LL), clrsb_ll(-llbit - 1LL) };
        for (int j = 0; j < 5; j += 1)
        {
            l_hash = (l_hash ^ (unsigned long long)(unsigned)lvals[j]) * 1099511628211ULL;
            ll_hash = (ll_hash ^ (unsigned long long)(unsigned)llvals[j]) * 1099511628211ULL;
        }
    }
    const long long ll_edges[] = { 0LL, -1LL, 1LL, -2LL, LLONG_MAX, LLONG_MIN, LLONG_MAX - 1LL, LLONG_MIN + 1LL };
    for (int i = 0; i < (int)(sizeof(ll_edges) / sizeof(ll_edges[0])); i += 1)
    {
        printf("%d%c", clrsb_ll(ll_edges[i]), i + 1 == (int)(sizeof(ll_edges) / sizeof(ll_edges[0])) ? '\n' : ' ');
    }
    printf("hashes=%llx %llx\n", l_hash, ll_hash);

    printf("fold=%u %u %u %u\n", clrsb_fold_direct(), clrsb_fold_inlined(0), clrsb_fold_inlined(-1), clrsb_fold_inlined(0x12345));
    printf("flips=%llx %llx\n", clrsb_sign_flips(0, -1L, 1LL), clrsb_sign_flips(0x1234, -0x5678L, LLONG_MIN));

    const unsigned long long c0 = clrsb_conversions(
        -1, 0xffu, -2, 0xffffu, 1, 0x80000000u, 0x100000000UL, 0x1ffffffffULL, -7.75f, 63.5,
        ((__int128)5 << 64) | 0x80000000u, 1, -1, 63u, -1L, 0x100000000UL);
    const unsigned long long c1 = clrsb_conversions(
        0, 0u, 0, 0u, 0, 0xffffffffu, 0x8000000000000000UL, 0x7fffffffffffffffULL, 0.0f, -0.25,
        (__int128)-1, 0, 0, 0u, 0x4000000000L, 0x1ffffffffUL);
    printf("conv=%llx %llx\n", c0, c1);

    printf("types=%d\n", clrsb_result_types(0, -1L, 42LL));
    printf("eval=%d %d\n", clrsb_single_eval(0, -1L, 0LL), clrsb_single_eval(-2, 1024L, -9999999999LL));

    long long out[3] = { 0, 0, 0 };
    const unsigned long long lr0 = clrsb_live_regs(0, -1L, 0LL, out);
    const unsigned long long lr1 = clrsb_live_regs(INT_MIN, LONG_MAX, -2LL, out);
    printf("live=%llx %llx %lld %lld %lld\n", lr0, lr1, out[0], out[1], out[2]);

    const short v4_a[2] = { 0, 0 };
    const short v4_b[2] = { -1, -1 };
    const short v4_c[2] = { 0, (short)-32768 };
    const int v8_a[2] = { 0, 0 };
    const int v8_b[2] = { -1, -1 };
    const int v8_c[2] = { 1, INT_MIN };
    printf("vcast=%llx %llx %llx\n",
           clrsb_explicit_vector_casts(v4_a, v8_a),
           clrsb_explicit_vector_casts(v4_b, v8_b),
           clrsb_explicit_vector_casts(v4_c, v8_c));
    return 0;
}
