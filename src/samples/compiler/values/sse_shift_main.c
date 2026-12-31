// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Independent caller exercising sse_shift.c and printing exact lane results for comparison (#6787).
#include "sse_shift.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void print_v4(const char* tag, SsV4si v)
{
    unsigned u[4];
    memcpy(u, &v, sizeof(u));
    printf("%s %08x %08x %08x %08x\n", tag, u[0], u[1], u[2], u[3]);
}

static void print_m128(const char* tag, __m128i v)
{
    unsigned u[4];
    memcpy(u, &v, sizeof(u));
    printf("%s %08x %08x %08x %08x\n", tag, u[0], u[1], u[2], u[3]);
}

int main(void)
{
    for (const SsTyped* t = ss_typed; t->text != 0; t += 1)
    {
        printf("type %s %d %lu %lu\n", t->text, t->kind, t->size, t->alignment);
    }

    print_v4("init_sll_0", ss_init_sll_0);
    print_v4("init_sll_2", ss_init_sll_2);
    print_v4("init_sll_31", ss_init_sll_31);
    print_v4("init_sll_32", ss_init_sll_32);
    print_v4("init_sll_255", ss_init_sll_255);
    print_v4("init_sll_256", ss_init_sll_256);
    print_v4("init_sll_neg1", ss_init_sll_neg1);
    print_v4("init_srl_1", ss_init_srl_1);
    print_v4("init_srl_31", ss_init_srl_31);
    print_v4("init_srl_32", ss_init_srl_32);
    print_v4("init_srl_256", ss_init_srl_256);
    print_v4("init_srl_neg1", ss_init_srl_neg1);
    print_v4("init_sra_1", ss_init_sra_1);
    print_v4("init_sra_31", ss_init_sra_31);
    print_v4("init_sra_32", ss_init_sra_32);
    print_v4("init_sra_255", ss_init_sra_255);
    print_v4("init_sra_256", ss_init_sra_256);
    print_v4("init_sra_neg1", ss_init_sra_neg1);
    print_v4("init_nested", ss_init_nested);
    print_m128("init_m128i", ss_init_m128i);
    print_v4("init_const_var", ss_init_const_var);
    print_v4("init_vec_arith", ss_init_vec_arith);
    print_v4("init_vec_xor", ss_init_vec_xor);
    print_v4("init_v4sf", ss_init_v4sf);
    print_v4("init_v4sf_arith", ss_init_v4sf_arith);
    print_v4("init_v2df", ss_init_v2df);
    print_v4("init_v16qi", ss_init_v16qi);
    print_v4("init_v4su", ss_init_v4su);
    print_v4("init_i128", ss_init_i128);
    print_v4("init_post_arith", ss_init_post_arith);
    print_v4("init_const_field", ss_init_const_field);
    print_v4("init_const_union", ss_init_const_union);
    print_v4("local_static", ss_local_static());

    const SsV4si inputs[3] = {
        { 0x12345678, (int)0x80000001u, -1, 0x7fffffff },
        { 0, 1, (int)0x80000000u, (int)0xdeadbeefu },
        { 8, -4, 21, 9 },
    };
    const int counts[] = { 0, 1, 2, 15, 31, 32, 33, 63, 255, 256, -1, -32, INT_MIN, INT_MAX };

    for (unsigned i = 0u; i < 3u; i += 1u)
    {
        const SsV4si v = inputs[i];
        const __m128i m = (__m128i)v;
        for (unsigned j = 0u; j < (unsigned)(sizeof(counts) / sizeof(counts[0])); j += 1u)
        {
            const int c = counts[j];
            const SsV4si bsll = ss_builtin_sll(v, c);
            const SsV4si bsrl = ss_builtin_srl(v, c);
            const SsV4si bsra = ss_builtin_sra(v, c);
            const __m128i wsll = ss_wrap_sll(m, c);
            const __m128i wsrl = ss_wrap_srl(m, c);
            const __m128i wsra = ss_wrap_sra(m, c);
            unsigned a0[4];
            unsigned a1[4];
            unsigned a2[4];
            unsigned b0[4];
            unsigned b1[4];
            unsigned b2[4];
            memcpy(a0, &bsll, sizeof(a0));
            memcpy(a1, &bsrl, sizeof(a1));
            memcpy(a2, &bsra, sizeof(a2));
            memcpy(b0, &wsll, sizeof(b0));
            memcpy(b1, &wsrl, sizeof(b1));
            memcpy(b2, &wsra, sizeof(b2));
            const int match = (memcmp(a0, b0, sizeof(a0)) == 0) && (memcmp(a1, b1, sizeof(a1)) == 0) && (memcmp(a2, b2, sizeof(a2)) == 0);
            printf("rt %u %d %d %08x %08x %08x %08x | %08x %08x %08x %08x | %08x %08x %08x %08x\n",
                   i, c, match, a0[0], a0[1], a0[2], a0[3], a1[0], a1[1], a1[2], a1[3], a2[0], a2[1], a2[2], a2[3]);
        }
    }

    print_m128("wrap_imm2", ss_wrap_sll_imm2((__m128i)inputs[0]));
    print_m128("wrap_imm256", ss_wrap_srl_imm256((__m128i)inputs[0]));
    print_m128("wrap_imm_neg1", ss_wrap_sra_imm_neg1((__m128i)inputs[0]));

    SsV4si ib[24];
    __m128i iw[24];
    ss_imm_builtin_all(inputs[0], ib);
    ss_imm_wrap_all((__m128i)inputs[0], iw);
    for (unsigned k = 0u; k < 24u; k += 1u)
    {
        unsigned u0[4];
        unsigned u1[4];
        memcpy(u0, &ib[k], sizeof(u0));
        memcpy(u1, &iw[k], sizeof(u1));
        printf("imm %u %d %08x %08x %08x %08x\n", k, memcmp(u0, u1, sizeof(u0)) == 0, u0[0], u0[1], u0[2], u0[3]);
    }

    const SsV4su u4 = { 0xf0000001u, 0x00ff00ffu, 0x80000000u, 0x12345678u };
    const SsV16qi b16 = { 1, 2, 3, -128, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 127 };
    const SsV4sf f4 = { 1.5f, -2.25f, 0.0f, 1024.5f };
    const SsV2df d2 = { -3.5, 42.125 };
    print_v4("vconv_3", ss_vec_conv(u4, (__m128i)inputs[1], b16, f4, d2, 3));
    print_v4("vconv_neg1", ss_vec_conv(u4, (__m128i)inputs[1], b16, f4, d2, -1));

    const SsFields fields = { .u3 = 5u, .s5 = -3, .u9 = 256u };
    print_v4("cconv_0", ss_count_conv(inputs[0], 3, -2, 7u, 11L, 0x200000004LL, 31ULL, 1, 21u, &fields));
    print_v4("cconv_1", ss_count_conv(inputs[1], -1, 32, 256u, 0x100000001L, -1LL, 0x100000000ULL, 0, 5u, &fields));

    SsV4si vec_state = inputs[0];
    int cnt_state = 1;
    volatile int vcnt = 4;
    unsigned vec_calls = 0u;
    unsigned cnt_calls = 0u;
    SsV4si once_out[15];
    ss_eval_once(inputs[1], 5, &vec_state, &cnt_state, &vcnt, &vec_calls, &cnt_calls, once_out);
    printf("once_counts %u %u %d\n", vec_calls, cnt_calls, cnt_state);
    print_v4("once_state", vec_state);
    for (unsigned k = 0u; k < 15u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "once_%u", k);
        print_v4(label, once_out[k]);
    }

    unsigned uneval_calls = 0u;
    const unsigned long uneval_sum = ss_uneval_once(&vec_state, &uneval_calls);
    printf("uneval %lu %u\n", uneval_sum, uneval_calls);

    const __m128i m0 = (__m128i)inputs[0];
    const __m128i m1 = (__m128i)inputs[1];
    const __m128i m2 = (__m128i)inputs[2];
    print_m128("abi_2", ss_abi_many(m0, m1, m2, m0, m1, m2, m0, m1, m2, m0, 2));
    print_m128("abi_33", ss_abi_many(m2, m1, m0, m2, m1, m0, m2, m1, m0, m1, 33));
    print_v4("deep_0", ss_deep(inputs[0], inputs[1], 1, 7, 31));
    print_v4("deep_1", ss_deep(inputs[1], inputs[2], 32, 256, -1));
    return 0;
}
