// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Independent caller exercising sse_count_v.c and printing exact lane results for comparison (#6847).
#include "sse_count_v.h"
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void print_bytes(const char* tag, const void* p)
{
    uint64_t u[2];
    memcpy(u, p, sizeof(u));
    printf("%s %016llx %016llx\n", tag, (unsigned long long)u[0], (unsigned long long)u[1]);
}

static void ref_shift(const void* in_ptr, uint64_t cnt, unsigned width, unsigned dir, void* out_ptr)
{
    const uint64_t mask = UINT64_MAX >> (64u - width);
    const unsigned nlanes = 128u / width;
    uint8_t src[16];
    uint8_t dst[16];
    memcpy(src, in_ptr, 16u);
    memset(dst, 0, 16u);
    for (unsigned i = 0u; i < nlanes; i += 1u)
    {
        uint64_t x = 0u;
        const unsigned bytes = width / 8u;
        memcpy(&x, src + i * bytes, bytes);
        uint64_t want = 0u;
        if (dir == 0u)
        {
            want = cnt >= width ? 0u : ((x << cnt) & mask);
        }
        else if (dir == 1u)
        {
            want = cnt >= width ? 0u : (x >> cnt);
        }
        else
        {
            const uint64_t fill = (x >> (width - 1u)) != 0u ? mask : 0u;
            want = cnt >= width ? fill : ((x >> cnt) | (fill ^ (fill >> cnt)));
        }
        memcpy(dst + i * bytes, &want, bytes);
    }
    memcpy(out_ptr, dst, 16u);
}

static __m128i make_cnt(uint64_t lo, uint64_t hi)
{
    const uint64_t q[2] = { lo, hi };
    __m128i v;
    memcpy(&v, q, sizeof(v));
    return v;
}

int main(void)
{
    for (const ScvTyped* t = scv_typed; t->text != 0; t += 1)
    {
        printf("type %s %d %lu %lu\n", t->text, t->kind, t->size, t->alignment);
    }

    print_bytes("init_sllw_0", &scv_init_sllw_0);
    print_bytes("init_sllw_1", &scv_init_sllw_1);
    print_bytes("init_sllw_7", &scv_init_sllw_7);
    print_bytes("init_sllw_15", &scv_init_sllw_15);
    print_bytes("init_sllw_16", &scv_init_sllw_16);
    print_bytes("init_sllw_hi_ignored", &scv_init_sllw_hi_ignored);
    print_bytes("init_sllw_word1_nz", &scv_init_sllw_word1_nz);
    print_bytes("init_sllw_over32", &scv_init_sllw_over32);
    print_bytes("init_sllw_max", &scv_init_sllw_max);

    print_bytes("init_srlw_0", &scv_init_srlw_0);
    print_bytes("init_srlw_1", &scv_init_srlw_1);
    print_bytes("init_srlw_15", &scv_init_srlw_15);
    print_bytes("init_srlw_16", &scv_init_srlw_16);
    print_bytes("init_srlw_hi_ignored", &scv_init_srlw_hi_ignored);
    print_bytes("init_srlw_over32", &scv_init_srlw_over32);

    print_bytes("init_sraw_0", &scv_init_sraw_0);
    print_bytes("init_sraw_1", &scv_init_sraw_1);
    print_bytes("init_sraw_15", &scv_init_sraw_15);
    print_bytes("init_sraw_16", &scv_init_sraw_16);
    print_bytes("init_sraw_hi_ignored", &scv_init_sraw_hi_ignored);
    print_bytes("init_sraw_word1_nz", &scv_init_sraw_word1_nz);
    print_bytes("init_sraw_over32", &scv_init_sraw_over32);
    print_bytes("init_sraw_max", &scv_init_sraw_max);

    print_bytes("init_slld_0", &scv_init_slld_0);
    print_bytes("init_slld_1", &scv_init_slld_1);
    print_bytes("init_slld_31", &scv_init_slld_31);
    print_bytes("init_slld_32", &scv_init_slld_32);
    print_bytes("init_slld_hi_ignored", &scv_init_slld_hi_ignored);
    print_bytes("init_slld_over32", &scv_init_slld_over32);

    print_bytes("init_srld_0", &scv_init_srld_0);
    print_bytes("init_srld_1", &scv_init_srld_1);
    print_bytes("init_srld_31", &scv_init_srld_31);
    print_bytes("init_srld_32", &scv_init_srld_32);
    print_bytes("init_srld_over32", &scv_init_srld_over32);

    print_bytes("init_srad_0", &scv_init_srad_0);
    print_bytes("init_srad_1", &scv_init_srad_1);
    print_bytes("init_srad_31", &scv_init_srad_31);
    print_bytes("init_srad_32", &scv_init_srad_32);
    print_bytes("init_srad_hi_ignored", &scv_init_srad_hi_ignored);
    print_bytes("init_srad_over32", &scv_init_srad_over32);
    print_bytes("init_srad_sign64", &scv_init_srad_sign64);

    print_bytes("init_sllq_0", &scv_init_sllq_0);
    print_bytes("init_sllq_1", &scv_init_sllq_1);
    print_bytes("init_sllq_31", &scv_init_sllq_31);
    print_bytes("init_sllq_32", &scv_init_sllq_32);
    print_bytes("init_sllq_63", &scv_init_sllq_63);
    print_bytes("init_sllq_64", &scv_init_sllq_64);
    print_bytes("init_sllq_255", &scv_init_sllq_255);
    print_bytes("init_sllq_256", &scv_init_sllq_256);
    print_bytes("init_sllq_hi_ignored", &scv_init_sllq_hi_ignored);
    print_bytes("init_sllq_over32", &scv_init_sllq_over32);
    print_bytes("init_sllq_max", &scv_init_sllq_max);

    print_bytes("init_srlq_0", &scv_init_srlq_0);
    print_bytes("init_srlq_1", &scv_init_srlq_1);
    print_bytes("init_srlq_32", &scv_init_srlq_32);
    print_bytes("init_srlq_63", &scv_init_srlq_63);
    print_bytes("init_srlq_64", &scv_init_srlq_64);
    print_bytes("init_srlq_hi_ignored", &scv_init_srlq_hi_ignored);
    print_bytes("init_srlq_over32", &scv_init_srlq_over32);
    print_bytes("init_srlq_sign64", &scv_init_srlq_sign64);

    print_bytes("init_nested_w", &scv_init_nested_w);
    print_bytes("init_nested_d", &scv_init_nested_d);
    print_bytes("init_nested_q", &scv_init_nested_q);
    print_bytes("init_m128i_w", &scv_init_m128i_w);
    print_bytes("init_m128i_d", &scv_init_m128i_d);
    print_bytes("init_m128i_q", &scv_init_m128i_q);
    print_bytes("init_const_var", &scv_init_const_var);
    print_bytes("init_vec_arith", &scv_init_vec_arith);
    print_bytes("init_cnt_arith", &scv_init_cnt_arith);
    print_bytes("init_v4sf", &scv_init_v4sf);
    print_bytes("init_v2df", &scv_init_v2df);
    print_bytes("init_v16qi", &scv_init_v16qi);
    print_bytes("init_i128", &scv_init_i128);
    print_bytes("init_post_arith", &scv_init_post_arith);
    print_bytes("init_const_field", &scv_init_const_field);
    print_bytes("init_const_union", &scv_init_const_union);
    print_bytes("init_pack_w", &scv_init_pack.w);
    print_bytes("init_pack_d", &scv_init_pack.d);
    print_bytes("init_pack_q", &scv_init_pack.q);
    print_bytes("init_arr_0", &scv_init_arr[0]);
    print_bytes("init_arr_1", &scv_init_arr[1]);
    const ScvV2di ls = scv_local_static();
    print_bytes("local_static", &ls);

    const uint64_t inputs[3][2] = {
        { UINT64_C(0x80000001fffe7fff), UINT64_C(0xfffffff311220000) },
        { UINT64_C(0x0123456789abcdef), UINT64_C(0x80000001fedcba98) },
        { UINT64_MAX, UINT64_C(0x800000007fffffff) },
    };
    const uint64_t counts[] = {
        0u, 1u, 2u, 7u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u, 65u, 127u, 255u, 256u, 257u,
        UINT64_C(0x10000), UINT64_C(0x10001), UINT64_C(0x7fffffff), UINT64_C(0x80000000),
        UINT64_C(0x100000000), UINT64_C(0x100000001), UINT64_C(0x8000000000000000), UINT64_MAX,
    };
    const uint64_t highs[] = { 0u, 1u, UINT64_C(0x8877665544332211), UINT64_MAX };

    unsigned mismatches = 0u;
    uint64_t digest[2] = { 0u, 0u };
    for (unsigned i = 0u; i < 3u; i += 1u)
    {
        __m128i m;
        memcpy(&m, inputs[i], sizeof(m));
        for (unsigned j = 0u; j < (unsigned)(sizeof(counts) / sizeof(counts[0])); j += 1u)
        {
            const uint64_t lo = counts[j];
            for (unsigned h = 0u; h < (unsigned)(sizeof(highs) / sizeof(highs[0])); h += 1u)
            {
                const __m128i cnt = make_cnt(lo, highs[h]);
                const ScvV8hi b_w[3] = {
                    scv_psllw((ScvV8hi)m, (ScvV8hi)cnt),
                    scv_psrlw((ScvV8hi)m, (ScvV8hi)cnt),
                    scv_psraw((ScvV8hi)m, (ScvV8hi)cnt),
                };
                const __m128i w_w[3] = { scv_wrap_sllw(m, cnt), scv_wrap_srlw(m, cnt), scv_wrap_sraw(m, cnt) };
                const ScvV4si b_d[3] = {
                    scv_pslld((ScvV4si)m, (ScvV4si)cnt),
                    scv_psrld((ScvV4si)m, (ScvV4si)cnt),
                    scv_psrad((ScvV4si)m, (ScvV4si)cnt),
                };
                const __m128i w_d[3] = { scv_wrap_slld(m, cnt), scv_wrap_srld(m, cnt), scv_wrap_srad(m, cnt) };
                const ScvV2di b_q[2] = { scv_psllq((ScvV2di)m, (ScvV2di)cnt), scv_psrlq((ScvV2di)m, (ScvV2di)cnt) };
                const __m128i w_q[2] = { scv_wrap_sllq(m, cnt), scv_wrap_srlq(m, cnt) };

                for (unsigned d = 0u; d < 3u; d += 1u)
                {
                    uint64_t ref[2];
                    uint64_t got[2];
                    ref_shift(inputs[i], lo, 16u, d, ref);
                    memcpy(got, &b_w[d], sizeof(got));
                    if (memcmp(ref, got, 16u) != 0 || memcmp(&b_w[d], &w_w[d], 16u) != 0)
                    {
                        mismatches += 1u;
                    }
                    digest[0] ^= got[0] + (uint64_t)(i * 1000u + j * 10u + h + d);
                    digest[1] ^= got[1];
                }
                for (unsigned d = 0u; d < 3u; d += 1u)
                {
                    uint64_t ref[2];
                    uint64_t got[2];
                    ref_shift(inputs[i], lo, 32u, d, ref);
                    memcpy(got, &b_d[d], sizeof(got));
                    if (memcmp(ref, got, 16u) != 0 || memcmp(&b_d[d], &w_d[d], 16u) != 0)
                    {
                        mismatches += 1u;
                    }
                    digest[0] ^= got[0];
                    digest[1] ^= got[1] + (uint64_t)(j * 17u + d);
                }
                for (unsigned d = 0u; d < 2u; d += 1u)
                {
                    uint64_t ref[2];
                    uint64_t got[2];
                    ref_shift(inputs[i], lo, 64u, d, ref);
                    memcpy(got, &b_q[d], sizeof(got));
                    if (memcmp(ref, got, 16u) != 0 || memcmp(&b_q[d], &w_q[d], 16u) != 0)
                    {
                        mismatches += 1u;
                    }
                    digest[0] ^= got[0] + (uint64_t)(h * 31u + d);
                    digest[1] ^= got[1];
                }
            }
        }
    }
    printf("rt_matrix %u %016llx %016llx\n", mismatches, (unsigned long long)digest[0], (unsigned long long)digest[1]);

    __m128i m0;
    __m128i m1;
    __m128i m2;
    memcpy(&m0, inputs[0], sizeof(m0));
    memcpy(&m1, inputs[1], sizeof(m1));
    memcpy(&m2, inputs[2], sizeof(m2));

    __m128i cw[11];
    __m128i cd[10];
    __m128i cq[10];
    scv_const_w(m0, cw);
    scv_const_d(m1, cd);
    scv_const_q(m1, cq);
    for (unsigned k = 0u; k < 11u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "cw_%u", k);
        print_bytes(label, &cw[k]);
    }
    for (unsigned k = 0u; k < 10u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "cd_%u", k);
        print_bytes(label, &cd[k]);
    }
    for (unsigned k = 0u; k < 10u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "cq_%u", k);
        print_bytes(label, &cq[k]);
    }

    const ScvV8hu u8 = { 0xf001u, 0x00ffu, 0x8000u, 0x1234u, 0x5678u, 0x9abcu, 0xdef0u, 0xffffu };
    const ScvV4su u4 = { 0xf0000001u, 0x00ff00ffu, 0x80000000u, 0x12345678u };
    const ScvV2du u2 = { UINT64_C(0xf000000100ff00ff), UINT64_C(0x8000000012345678) };
    const ScvV16qi b16 = { 1, 2, 3, -128, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 127 };
    const ScvV4sf f4 = { 1.5f, -2.25f, 0.0f, 1024.5f };
    const ScvV2df d2 = { -3.5, 42.125 };
    const ScvV2du cnt_u2 = { 5ULL, UINT64_C(0xdeadbeefcafebabe) };
    const ScvV16qi cnt_b16 = { 7, 0, 0, 0, 0, 0, 0, 0, -1, 2, 3, 4, 5, 6, 7, 8 };
    const ScvV8hu cnt_u8 = { 33u, 0u, 0u, 0u, 0xffffu, 0x1234u, 0x5678u, 0x9abcu };
    const ScvV8hi r_cw = scv_conv_w(u8, m0, b16, f4, d2, cnt_u2);
    const ScvV4si r_cd = scv_conv_d(u4, m1, (ScvV8hi)m0, f4, d2, cnt_b16);
    const ScvV2di r_cq = scv_conv_q(u2, m2, (ScvV4si)m1, f4, d2, cnt_u8);
    print_bytes("conv_w", &r_cw);
    print_bytes("conv_d", &r_cd);
    print_bytes("conv_q", &r_cq);

    const __m128i self0 = scv_self_shift(make_cnt(3u, UINT64_C(0x80000001fedcba98)));
    const __m128i self1 = scv_self_shift(make_cnt(UINT64_C(0x100000001), UINT64_C(0x80000001fedcba98)));
    print_bytes("self_0", &self0);
    print_bytes("self_1", &self1);

    ScvV8hi ws = (ScvV8hi)m0;
    ScvV8hi wcs = (ScvV8hi)make_cnt(3u, 99u);
    volatile ScvV8hi wvv = (ScvV8hi)m1;
    volatile ScvV8hi wvc = (ScvV8hi)make_cnt(5u, 77u);
    unsigned wc0 = 0u;
    unsigned wc1 = 0u;
    ScvV8hi wout[7];
    scv_eval_once_w((ScvV8hi)m2, (ScvV8hi)make_cnt(4u, UINT64_MAX), &ws, &wcs, &wvv, &wvc, &wc0, &wc1, wout);
    printf("once_w_counts %u %u\n", wc0, wc1);
    print_bytes("once_w_state", &ws);
    for (unsigned k = 0u; k < 7u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "once_w_%u", k);
        print_bytes(label, &wout[k]);
    }

    ScvV4si ds = (ScvV4si)m1;
    ScvV4si dcs = (ScvV4si)make_cnt(5u, 88u);
    volatile ScvV4si dvv = (ScvV4si)m2;
    volatile ScvV4si dvc = (ScvV4si)make_cnt(7u, 66u);
    unsigned dc0 = 0u;
    unsigned dc1 = 0u;
    ScvV4si dout[7];
    scv_eval_once_d((ScvV4si)m0, (ScvV4si)make_cnt(9u, UINT64_MAX), &ds, &dcs, &dvv, &dvc, &dc0, &dc1, dout);
    printf("once_d_counts %u %u\n", dc0, dc1);
    print_bytes("once_d_state", &ds);
    for (unsigned k = 0u; k < 7u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "once_d_%u", k);
        print_bytes(label, &dout[k]);
    }

    ScvV2di qs = (ScvV2di)m2;
    ScvV2di qcs = (ScvV2di)make_cnt(7u, 77u);
    volatile ScvV2di qvv = (ScvV2di)m0;
    volatile ScvV2di qvc = (ScvV2di)make_cnt(33u, 55u);
    unsigned qc0 = 0u;
    unsigned qc1 = 0u;
    ScvV2di qout[6];
    scv_eval_once_q((ScvV2di)m1, (ScvV2di)make_cnt(17u, UINT64_MAX), &qs, &qcs, &qvv, &qvc, &qc0, &qc1, qout);
    printf("once_q_counts %u %u\n", qc0, qc1);
    print_bytes("once_q_state", &qs);
    for (unsigned k = 0u; k < 6u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "once_q_%u", k);
        print_bytes(label, &qout[k]);
    }

    __m128i bout[8];
    const unsigned bcnt = scv_eval_once_both(m1, make_cnt(5u, UINT64_C(0x123456789abcdef0)), bout);
    printf("once_both %x\n", bcnt);
    for (unsigned k = 0u; k < 8u; k += 1u)
    {
        char label[16];
        snprintf(label, sizeof(label), "once_b_%u", k);
        print_bytes(label, &bout[k]);
    }

    unsigned uneval_calls = 0u;
    const unsigned long uneval_sum = scv_uneval_once(&qs, &uneval_calls);
    printf("uneval %lu %u\n", uneval_sum, uneval_calls);

    const __m128i abi0 = scv_abi_many(m0, m1, m2, m0, m1, m2, m0, m1, m2, m0, make_cnt(5u, UINT64_MAX));
    const __m128i abi1 = scv_abi_many(m2, m1, m0, m2, m1, m0, m2, m1, m0, m1, make_cnt(UINT64_C(0x100000001), 0u));
    print_bytes("abi_0", &abi0);
    print_bytes("abi_1", &abi1);

    const __m128i deep0 = scv_deep(m0, m1, make_cnt(3u, 1u), make_cnt(11u, 2u), make_cnt(19u, 3u));
    const __m128i deep1 = scv_deep(m1, m2, make_cnt(16u, 0u), make_cnt(32u, 0u), make_cnt(UINT64_C(0x100000001), 0u));
    print_bytes("deep_0", &deep0);
    print_bytes("deep_1", &deep1);
    return 0;
}
