// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Independent caller exercising sse_shift_q.c and printing exact 64-bit lane results for comparison (#6832).
#include "sse_shift_q.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void print_v2(const char* tag, SqV2di v)
{
    unsigned long long u[2];
    memcpy(u, &v, sizeof(u));
    printf("%s %016llx %016llx\n", tag, u[0], u[1]);
}

static void print_m128(const char* tag, __m128i v)
{
    unsigned long long u[2];
    memcpy(u, &v, sizeof(u));
    printf("%s %016llx %016llx\n", tag, u[0], u[1]);
}

int main(void)
{
    for (const SqTyped* t = sq_typed; t->text != 0; t += 1)
    {
        printf("type %s %d %lu %lu\n", t->text, t->kind, t->size, t->alignment);
    }

    print_v2("init_sll_0", sq_init_sll_0);
    print_v2("init_sll_1", sq_init_sll_1);
    print_v2("init_sll_4", sq_init_sll_4);
    print_v2("init_sll_31", sq_init_sll_31);
    print_v2("init_sll_32", sq_init_sll_32);
    print_v2("init_sll_33", sq_init_sll_33);
    print_v2("init_sll_63", sq_init_sll_63);
    print_v2("init_sll_64", sq_init_sll_64);
    print_v2("init_sll_65", sq_init_sll_65);
    print_v2("init_sll_255", sq_init_sll_255);
    print_v2("init_sll_256", sq_init_sll_256);
    print_v2("init_sll_neg1", sq_init_sll_neg1);
    print_v2("init_sll_intmin", sq_init_sll_intmin);
    print_v2("init_sll_intmax", sq_init_sll_intmax);
    print_v2("init_srl_0", sq_init_srl_0);
    print_v2("init_srl_1", sq_init_srl_1);
    print_v2("init_srl_4", sq_init_srl_4);
    print_v2("init_srl_31", sq_init_srl_31);
    print_v2("init_srl_32", sq_init_srl_32);
    print_v2("init_srl_33", sq_init_srl_33);
    print_v2("init_srl_63", sq_init_srl_63);
    print_v2("init_srl_64", sq_init_srl_64);
    print_v2("init_srl_65", sq_init_srl_65);
    print_v2("init_srl_255", sq_init_srl_255);
    print_v2("init_srl_256", sq_init_srl_256);
    print_v2("init_srl_neg1", sq_init_srl_neg1);
    print_v2("init_srl_intmin", sq_init_srl_intmin);
    print_v2("init_srl_intmax", sq_init_srl_intmax);
    print_v2("init_nested", sq_init_nested);
    print_m128("init_m128i", sq_init_m128i);
    print_v2("init_const_var", sq_init_const_var);
    print_v2("init_trunc_cnt", sq_init_trunc_cnt);
    print_v2("init_trunc_32", sq_init_trunc_32);
    print_v2("init_trunc_64", sq_init_trunc_64);
    print_v2("init_complex_cnt", sq_init_complex_cnt);
    print_v2("init_vec_arith", sq_init_vec_arith);
    print_v2("init_vec_xor", sq_init_vec_xor);
    print_v2("init_v4sf", sq_init_v4sf);
    print_v2("init_v4sf_arith", sq_init_v4sf_arith);
    print_v2("init_v2df", sq_init_v2df);
    print_v2("init_v16qi", sq_init_v16qi);
    print_v2("init_v4su", sq_init_v4su);
    print_v2("init_v2du", sq_init_v2du);
    print_v2("init_i128", sq_init_i128);
    print_v2("init_post_arith", sq_init_post_arith);
    print_v2("init_const_field", sq_init_const_field);
    print_v2("init_const_union", sq_init_const_union);
    print_v2("local_static", sq_local_static());

    const SqV2di inputs[3] = {
        { 0x0123456789abcdefLL, (long long)0x80000001fedcba98ULL },
        { -1LL, (long long)0x8000000000000000ULL },
        { 0, 0x7fffffffffffffffLL },
    };
    const int counts[] = { 0, 1, 2, 4, 15, 31, 32, 33, 62, 63, 64, 65, 127, 255, 256, -1, -64, INT_MIN, INT_MAX };

    for (unsigned i = 0u; i < 3u; i += 1u)
    {
        const SqV2di v = inputs[i];
        const __m128i m = (__m128i)v;
        for (unsigned j = 0u; j < (unsigned)(sizeof(counts) / sizeof(counts[0])); j += 1u)
        {
            const int c = counts[j];
            const SqV2di bsll = sq_builtin_sll(v, c);
            const SqV2di bsrl = sq_builtin_srl(v, c);
            const SqV2di repro = sq_repro(v, c);
            const __m128i wsll = sq_wrap_sll(m, c);
            const __m128i wsrl = sq_wrap_srl(m, c);
            unsigned long long a0[2];
            unsigned long long a1[2];
            unsigned long long a2[2];
            unsigned long long b0[2];
            unsigned long long b1[2];
            memcpy(a0, &bsll, sizeof(a0));
            memcpy(a1, &bsrl, sizeof(a1));
            memcpy(a2, &repro, sizeof(a2));
            memcpy(b0, &wsll, sizeof(b0));
            memcpy(b1, &wsrl, sizeof(b1));
            const int match = (memcmp(a0, b0, sizeof(a0)) == 0) && (memcmp(a1, b1, sizeof(a1)) == 0);
            printf("rt %u %d %d %016llx %016llx | %016llx %016llx | %016llx %016llx\n",
                   i, c, match, a0[0], a0[1], a1[0], a1[1], a2[0], a2[1]);
        }
    }

    print_m128("wrap_imm4", sq_wrap_sll_imm4((__m128i)inputs[0]));
    print_m128("wrap_imm32", sq_wrap_srl_imm32((__m128i)inputs[0]));
    print_m128("wrap_imm64", sq_wrap_sll_imm64((__m128i)inputs[0]));
    print_m128("wrap_imm256", sq_wrap_srl_imm256((__m128i)inputs[0]));
    print_m128("wrap_imm_neg1", sq_wrap_sll_imm_neg1((__m128i)inputs[0]));

    SqV2di ib[22];
    __m128i iw[22];
    sq_imm_builtin_all(inputs[0], ib);
    sq_imm_wrap_all((__m128i)inputs[0], iw);
    for (unsigned k = 0u; k < 22u; k += 1u)
    {
        unsigned long long u0[2];
        unsigned long long u1[2];
        memcpy(u0, &ib[k], sizeof(u0));
        memcpy(u1, &iw[k], sizeof(u1));
        printf("imm %u %d %016llx %016llx\n", k, memcmp(u0, u1, sizeof(u0)) == 0, u0[0], u0[1]);
    }

    const SqV2du u2 = { 0xf000000100ff00ffULL, 0x8000000012345678ULL };
    const SqV4si i4 = { 0x12345678, (int)0x80000001u, -1, 0x7fffffff };
    const SqV16qi b16 = { 1, 2, 3, -128, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 127 };
    const SqV4sf f4 = { 1.5f, -2.25f, 0.0f, 1024.5f };
    const SqV2df d2 = { -3.5, 42.125 };
    print_v2("vconv_33", sq_vec_conv(u2, (__m128i)inputs[1], i4, b16, f4, d2, 33));
    print_v2("vconv_neg1", sq_vec_conv(u2, (__m128i)inputs[1], i4, b16, f4, d2, -1));

    const SqFields fields = { .u3 = 5u, .s5 = -3, .u9 = 256u };
    print_v2("cconv_0", sq_count_conv(inputs[0], 3, -2, 33u, 11L, 0x200000020LL, 63ULL, 1, 45u, &fields));
    print_v2("cconv_1", sq_count_conv(inputs[1], -1, 64, 256u, 0x100000001L, -1LL, 0x100000000ULL, 0, 5u, &fields));

    SqV2di vec_state = inputs[0];
    int cnt_state = 1;
    volatile int vcnt = 33;
    unsigned vec_calls = 0u;
    unsigned cnt_calls = 0u;
    SqV2di once_out[11];
    sq_eval_once(inputs[1], 32, &vec_state, &cnt_state, &vcnt, &vec_calls, &cnt_calls, once_out);
    printf("once_counts %u %u %d\n", vec_calls, cnt_calls, cnt_state);
    print_v2("once_state", vec_state);
    for (unsigned k = 0u; k < 11u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "once_%u", k);
        print_v2(label, once_out[k]);
    }

    unsigned uneval_calls = 0u;
    const unsigned long uneval_sum = sq_uneval_once(&vec_state, &uneval_calls);
    printf("uneval %lu %u\n", uneval_sum, uneval_calls);

    const __m128i m0 = (__m128i)inputs[0];
    const __m128i m1 = (__m128i)inputs[1];
    const __m128i m2 = (__m128i)inputs[2];
    print_m128("abi_33", sq_abi_many(m0, m1, m2, m0, m1, m2, m0, m1, m2, m0, 33));
    print_m128("abi_65", sq_abi_many(m2, m1, m0, m2, m1, m0, m2, m1, m0, m1, 65));
    print_v2("deep_0", sq_deep(inputs[0], inputs[1], 1, 33, 63));
    print_v2("deep_1", sq_deep(inputs[1], inputs[2], 64, 256, -1));
    return 0;
}
