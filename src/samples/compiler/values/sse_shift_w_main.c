// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Independent caller exercising sse_shift_w.c and printing exact 16-bit lane results for comparison (#6846).
#include "sse_shift_w.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void print_v8(const char* tag, SwV8hi v)
{
    unsigned short u[8];
    memcpy(u, &v, sizeof(u));
    printf("%s %04x %04x %04x %04x %04x %04x %04x %04x\n", tag, u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7]);
}

static void print_m128(const char* tag, __m128i v)
{
    unsigned short u[8];
    memcpy(u, &v, sizeof(u));
    printf("%s %04x %04x %04x %04x %04x %04x %04x %04x\n", tag, u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7]);
}

int main(void)
{
    for (const SwTyped* t = sw_typed; t->text != 0; t += 1)
    {
        printf("type %s %d %lu %lu\n", t->text, t->kind, t->size, t->alignment);
    }

    print_v8("init_sll_0", sw_init_sll_0);
    print_v8("init_sll_1", sw_init_sll_1);
    print_v8("init_sll_7", sw_init_sll_7);
    print_v8("init_sll_15", sw_init_sll_15);
    print_v8("init_sll_16", sw_init_sll_16);
    print_v8("init_sll_17", sw_init_sll_17);
    print_v8("init_sll_255", sw_init_sll_255);
    print_v8("init_sll_256", sw_init_sll_256);
    print_v8("init_sll_neg1", sw_init_sll_neg1);
    print_v8("init_sll_intmin", sw_init_sll_intmin);
    print_v8("init_sll_intmax", sw_init_sll_intmax);
    print_v8("init_srl_0", sw_init_srl_0);
    print_v8("init_srl_1", sw_init_srl_1);
    print_v8("init_srl_7", sw_init_srl_7);
    print_v8("init_srl_15", sw_init_srl_15);
    print_v8("init_srl_16", sw_init_srl_16);
    print_v8("init_srl_17", sw_init_srl_17);
    print_v8("init_srl_255", sw_init_srl_255);
    print_v8("init_srl_256", sw_init_srl_256);
    print_v8("init_srl_neg1", sw_init_srl_neg1);
    print_v8("init_srl_intmin", sw_init_srl_intmin);
    print_v8("init_srl_intmax", sw_init_srl_intmax);
    print_v8("init_sra_0", sw_init_sra_0);
    print_v8("init_sra_1", sw_init_sra_1);
    print_v8("init_sra_7", sw_init_sra_7);
    print_v8("init_sra_15", sw_init_sra_15);
    print_v8("init_sra_16", sw_init_sra_16);
    print_v8("init_sra_17", sw_init_sra_17);
    print_v8("init_sra_255", sw_init_sra_255);
    print_v8("init_sra_256", sw_init_sra_256);
    print_v8("init_sra_neg1", sw_init_sra_neg1);
    print_v8("init_sra_intmin", sw_init_sra_intmin);
    print_v8("init_sra_intmax", sw_init_sra_intmax);
    print_v8("init_nested", sw_init_nested);
    print_m128("init_m128i", sw_init_m128i);
    print_v8("init_const_var", sw_init_const_var);
    print_v8("init_trunc_cnt", sw_init_trunc_cnt);
    print_v8("init_trunc_16", sw_init_trunc_16);
    print_v8("init_trunc_neg1", sw_init_trunc_neg1);
    print_v8("init_complex_cnt", sw_init_complex_cnt);
    print_v8("init_vec_arith", sw_init_vec_arith);
    print_v8("init_vec_xor", sw_init_vec_xor);
    print_v8("init_v4sf", sw_init_v4sf);
    print_v8("init_v4sf_arith", sw_init_v4sf_arith);
    print_v8("init_v2df", sw_init_v2df);
    print_v8("init_v16qi", sw_init_v16qi);
    print_v8("init_v8hu", sw_init_v8hu);
    print_v8("init_v4su", sw_init_v4su);
    print_v8("init_i128", sw_init_i128);
    print_v8("init_post_arith", sw_init_post_arith);
    print_v8("init_const_field", sw_init_const_field);
    print_v8("init_const_union", sw_init_const_union);
    print_v8("local_static", sw_local_static());

    const SwV8hi inputs[3] = {
        { -2, 1, -32768, 0, 0x7fff, 0x1122, -13, -1 },
        { 0x1234, 0x5678, (short)0x9abcu, (short)0xdef0u, (short)0x8001u, 0x4000, 0x00ff, (short)0xff00u },
        { -1, 0, -32768, 32767, -256, 256, -32767, 1 },
    };
    const int counts[] = { 0, 1, 2, 7, 14, 15, 16, 17, 31, 32, 63, 64, 127, 255, 256, 257, -1, -16, -256, INT_MIN, INT_MAX };

    for (unsigned i = 0u; i < 3u; i += 1u)
    {
        const SwV8hi v = inputs[i];
        const __m128i m = (__m128i)v;
        for (unsigned j = 0u; j < (unsigned)(sizeof(counts) / sizeof(counts[0])); j += 1u)
        {
            const int c = counts[j];
            const SwV8hi bsll = sw_builtin_sll(v, c);
            const SwV8hi bsrl = sw_builtin_srl(v, c);
            const SwV8hi bsra = sw_builtin_sra(v, c);
            const __m128i wsll = sw_wrap_sll(m, c);
            const __m128i wsrl = sw_wrap_srl(m, c);
            const __m128i wsra = sw_wrap_sra(m, c);
            const __m128i repro = sw_repro(m, c);
            unsigned short a0[8];
            unsigned short a1[8];
            unsigned short a2[8];
            unsigned short b0[8];
            unsigned short b1[8];
            unsigned short b2[8];
            unsigned short b3[8];
            memcpy(a0, &bsll, sizeof(a0));
            memcpy(a1, &bsrl, sizeof(a1));
            memcpy(a2, &bsra, sizeof(a2));
            memcpy(b0, &wsll, sizeof(b0));
            memcpy(b1, &wsrl, sizeof(b1));
            memcpy(b2, &wsra, sizeof(b2));
            memcpy(b3, &repro, sizeof(b3));
            const int match = (memcmp(a0, b0, sizeof(a0)) == 0) && (memcmp(a1, b1, sizeof(a1)) == 0) &&
                              (memcmp(a2, b2, sizeof(a2)) == 0) && (memcmp(a2, b3, sizeof(a2)) == 0);
            printf("rt %u %d %d %04x%04x%04x%04x%04x%04x%04x%04x | %04x%04x%04x%04x%04x%04x%04x%04x | %04x%04x%04x%04x%04x%04x%04x%04x\n",
                   i, c, match,
                   a0[0], a0[1], a0[2], a0[3], a0[4], a0[5], a0[6], a0[7],
                   a1[0], a1[1], a1[2], a1[3], a1[4], a1[5], a1[6], a1[7],
                   a2[0], a2[1], a2[2], a2[3], a2[4], a2[5], a2[6], a2[7]);
        }
    }

    print_m128("wrap_imm7", sw_wrap_sll_imm7((__m128i)inputs[0]));
    print_m128("wrap_imm16", sw_wrap_srl_imm16((__m128i)inputs[0]));
    print_m128("wrap_imm256", sw_wrap_sra_imm256((__m128i)inputs[0]));
    print_m128("wrap_imm_neg1", sw_wrap_sra_imm_neg1((__m128i)inputs[0]));

    SwV8hi ib[27];
    __m128i iw[27];
    sw_imm_builtin_all(inputs[0], ib);
    sw_imm_wrap_all((__m128i)inputs[0], iw);
    for (unsigned k = 0u; k < 27u; k += 1u)
    {
        unsigned short u0[8];
        unsigned short u1[8];
        memcpy(u0, &ib[k], sizeof(u0));
        memcpy(u1, &iw[k], sizeof(u1));
        printf("imm %u %d %04x %04x %04x %04x %04x %04x %04x %04x\n",
               k, memcmp(u0, u1, sizeof(u0)) == 0, u0[0], u0[1], u0[2], u0[3], u0[4], u0[5], u0[6], u0[7]);
    }

    const SwV8hu u8 = { 0xf001u, 0x00ffu, 0x8000u, 0x1234u, 0x5678u, 0x9abcu, 0xdef0u, 0xffffu };
    const SwV4si i4 = { 0x12345678, (int)0x80000001u, -1, 0x7fffffff };
    const SwV16qi b16 = { 1, 2, 3, -128, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 127 };
    const SwV4sf f4 = { 1.5f, -2.25f, 0.0f, 1024.5f };
    const SwV2df d2 = { -3.5, 42.125 };
    print_v8("vconv_7", sw_vec_conv(u8, (__m128i)inputs[1], i4, b16, f4, d2, 7));
    print_v8("vconv_neg1", sw_vec_conv(u8, (__m128i)inputs[1], i4, b16, f4, d2, -1));

    const SwFields fields = { .u3 = 5u, .s5 = -3, .u9 = 256u };
    print_v8("cconv_0", sw_count_conv(inputs[0], 3, 7u, -2, 15u, 11u, 9L, 0x200000004LL, 15ULL, 1, 21u, &fields));
    print_v8("cconv_1", sw_count_conv(inputs[1], -1, 16u, 16, 256u, 256u, 0x100000001L, -1LL, 0x100000000ULL, 0, 5u, &fields));

    SwV8hi vec_state = inputs[0];
    int cnt_state = 1;
    volatile int vcnt = 7;
    unsigned vec_calls = 0u;
    unsigned cnt_calls = 0u;
    SwV8hi once_out[15];
    sw_eval_once(inputs[1], 15, &vec_state, &cnt_state, &vcnt, &vec_calls, &cnt_calls, once_out);
    printf("once_counts %u %u %d\n", vec_calls, cnt_calls, cnt_state);
    print_v8("once_state", vec_state);
    for (unsigned k = 0u; k < 15u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "once_%u", k);
        print_v8(label, once_out[k]);
    }

    unsigned uneval_calls = 0u;
    const unsigned long uneval_sum = sw_uneval_once(&vec_state, &uneval_calls);
    printf("uneval %lu %u\n", uneval_sum, uneval_calls);

    const __m128i m0 = (__m128i)inputs[0];
    const __m128i m1 = (__m128i)inputs[1];
    const __m128i m2 = (__m128i)inputs[2];
    print_m128("abi_7", sw_abi_many(m0, m1, m2, m0, m1, m2, m0, m1, m2, m0, 7));
    print_m128("abi_17", sw_abi_many(m2, m1, m0, m2, m1, m0, m2, m1, m0, m1, 17));
    print_v8("deep_0", sw_deep(inputs[0], inputs[1], 1, 7, 15));
    print_v8("deep_1", sw_deep(inputs[1], inputs[2], 16, 256, -1));
    return 0;
}
