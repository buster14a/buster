// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Defined C oracle and runtime driver for sse2_madd.c (#6864).
#include "sse2_madd.h"
#include <stdio.h>
#include <string.h>

static int sm_failures = 0;
static uint64_t sm_checksum = UINT64_C(1469598103934665603);

static int32_t sm_oracle_lane(int16_t a0, int16_t a1, int16_t b0, int16_t b1)
{
    const int64_t p0 = (int64_t)a0 * (int64_t)b0;
    const int64_t p1 = (int64_t)a1 * (int64_t)b1;
    const uint32_t sum = (uint32_t)((uint64_t)p0 + (uint64_t)p1);
    int32_t res = 0;
    memcpy(&res, &sum, sizeof(res));
    return res;
}

static void sm_oracle_vec(const int16_t a[8], const int16_t b[8], int32_t out[4])
{
    for (int i = 0; i < 4; i += 1)
    {
        out[i] = sm_oracle_lane(a[2 * i], a[2 * i + 1], b[2 * i], b[2 * i + 1]);
    }
}

static void sm_mix_i32(const int32_t v[4])
{
    uint8_t bytes[16];
    memcpy(bytes, v, sizeof(bytes));
    for (int i = 0; i < 16; i += 1)
    {
        sm_checksum = (sm_checksum ^ bytes[i]) * UINT64_C(1099511628211);
    }
}

static void sm_check_lanes(const char* label, const void* got_ptr, const int32_t want[4])
{
    int32_t got[4];
    memcpy(got, got_ptr, sizeof(got));
    sm_mix_i32(got);
    if (memcmp(got, want, sizeof(got)) != 0)
    {
        fprintf(stderr, "FAIL %s: got [%08x %08x %08x %08x] want [%08x %08x %08x %08x]\n", label,
                (unsigned)got[0], (unsigned)got[1], (unsigned)got[2], (unsigned)got[3],
                (unsigned)want[0], (unsigned)want[1], (unsigned)want[2], (unsigned)want[3]);
        sm_failures += 1;
    }
}

static void sm_check_pair(const char* label, const int16_t a[8], const int16_t b[8])
{
    int32_t want[4];
    sm_oracle_vec(a, b, want);
    __m128i ma;
    __m128i mb;
    SmH8 ha;
    SmH8 hb;
    SmB16 bb;
    memcpy(&ma, a, sizeof(ma));
    memcpy(&mb, b, sizeof(mb));
    memcpy(&ha, a, sizeof(ha));
    memcpy(&hb, b, sizeof(hb));
    memcpy(&bb, b, sizeof(bb));

    const __m128i r_hdr = sm_reg_header(ma, mb);
    const SmI4 r_bi = sm_reg_builtin(ha, hb);
    const SmI4 r_lax = sm_reg_lax(ma, bb);
    const __m128i r_ord = sm_ordinary_wrapper(ma, mb);
    sm_check_lanes(label, &r_hdr, want);
    sm_check_lanes(label, &r_bi, want);
    sm_check_lanes(label, &r_lax, want);
    sm_check_lanes(label, &r_ord, want);

    __m128i out_a = _mm_setzero_si128();
    __m128i out_b = _mm_setzero_si128();
    const __m128i r_live = sm_reg_live(ma, mb, &out_a, &out_b);
    sm_check_lanes(label, &r_live, want);
    if (memcmp(&out_a, &ma, sizeof(ma)) != 0 || memcmp(&out_b, &mb, sizeof(mb)) != 0)
    {
        fprintf(stderr, "FAIL %s: live operand clobbered\n", label);
        sm_failures += 1;
    }

    int32_t a32[4];
    int32_t want_plus_a[4];
    memcpy(a32, a, sizeof(a32));
    for (int i = 0; i < 4; i += 1)
    {
        const uint32_t s = (uint32_t)want[i] + (uint32_t)a32[i];
        memcpy(&want_plus_a[i], &s, sizeof(s));
    }
    const __m128i r_rd = sm_reg_right_dies(ma, mb);
    sm_check_lanes(label, &r_rd, want_plus_a);

    __m128i m_out = _mm_setzero_si128();
    sm_mem_ptr(&ma, &mb, &m_out);
    sm_check_lanes(label, &m_out, want);

    uint8_t ubuf_a[20];
    uint8_t ubuf_b[20];
    uint8_t ubuf_o[20];
    memset(ubuf_a, 0xA5, sizeof(ubuf_a));
    memset(ubuf_b, 0x5A, sizeof(ubuf_b));
    memset(ubuf_o, 0xCC, sizeof(ubuf_o));
    memcpy(ubuf_a + 1, a, 16u);
    memcpy(ubuf_b + 3, b, 16u);
    sm_mem_unaligned(ubuf_a + 1, ubuf_b + 3, ubuf_o + 2);
    sm_check_lanes(label, ubuf_o + 2, want);

    volatile SmH8 vol_a = ha;
    volatile SmH8 vol_b = hb;
    volatile SmI4 vol_o;
    sm_mem_volatile(&vol_a, &vol_b, &vol_o);
    const SmI4 vol_copy = vol_o;
    sm_check_lanes(label, &vol_copy, want);

    const SmPair pair = {
        .tag = 0x12345678u,
        .lhs = ma,
        .mid = 0x9ABCDEF0u,
        .rhs = mb,
    };
    const __m128i r_st = sm_mem_struct(&pair);
    sm_check_lanes(label, &r_st, want);
}

int main(void)
{
    static const int16_t c_basic_a[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    static const int16_t c_basic_b[8] = { 10, 20, 30, 40, 50, 60, 70, 80 };
    static const int16_t c_wrap_a[8] = { -32768, -32768, -32768, 32767, 32767, 32767, -1, -32768 };
    static const int16_t c_wrap_b[8] = { -32768, -32768, 32767, -32768, 32767, 32767, 1, 1 };
    static const int16_t c_var_a[8] = { -32768, 1, 2, -3, 32767, -32768, 0, -1 };
    static const int16_t c_var_b[8] = { -32768, -32768, -4, 5, 32767, 32767, 99, -32768 };
    static const int16_t c_m128_a[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    static const int16_t c_m128_b[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
    static const int16_t c_loc_a[8] = { -32768, -32768, 100, -200, 300, -400, 500, -600 };
    static const int16_t c_loc_b[8] = { -32768, -32768, 3, 4, 5, 6, 7, 8 };
    int32_t want[4];

    sm_oracle_vec(c_basic_a, c_basic_b, want);
    sm_check_lanes("const_basic", &sm_const_basic, want);
    sm_oracle_vec(c_wrap_a, c_wrap_b, want);
    sm_check_lanes("const_min_wrap", &sm_const_min_wrap, want);
    sm_oracle_vec(c_var_a, c_var_b, want);
    sm_check_lanes("const_from_vars", &sm_const_from_vars, want);
    sm_oracle_vec(c_m128_a, c_m128_b, want);
    sm_check_lanes("const_m128i", &sm_const_m128i, want);
    sm_oracle_vec(c_loc_a, c_loc_b, want);
    const SmI4 loc_v = sm_static_local();
    sm_check_lanes("static_local", &loc_v, want);

    // All-minimum wraparound in every lane simultaneously and in each lane individually.
    static const int16_t all_min[8] = { -32768, -32768, -32768, -32768, -32768, -32768, -32768, -32768 };
    sm_check_pair("all_min_wrap", all_min, all_min);
    __m128i all_min_v;
    memcpy(&all_min_v, all_min, sizeof(all_min_v));
    sm_oracle_vec(all_min, all_min, want);
    const __m128i same_min = sm_reg_same(all_min_v);
    sm_check_lanes("same_all_min", &same_min, want);

    for (int lane = 0; lane < 4; lane += 1)
    {
        int16_t a[8] = { 0 };
        int16_t b[8] = { 0 };
        a[2 * lane] = -32768;
        a[2 * lane + 1] = -32768;
        b[2 * lane] = -32768;
        b[2 * lane + 1] = -32768;
        sm_check_pair("single_lane_min_wrap", a, b);
    }

    // Pair boundary isolation: every single word position and cross-pair adjacent words.
    for (int w = 0; w < 8; w += 1)
    {
        int16_t a[8] = { 0 };
        int16_t b[8] = { 0 };
        a[w] = -32768;
        b[w] = 1;
        sm_check_pair("sign_ext_single_word", a, b);
        if (w + 1 < 8)
        {
            int16_t ca[8] = { 0 };
            int16_t cb[8] = { 0 };
            ca[w] = 300;
            ca[w + 1] = -500;
            cb[w] = 7;
            cb[w + 1] = 11;
            sm_check_pair("adjacent_word_boundary", ca, cb);
        }
    }

    // Edge-value matrix: signed extremes, near-wraparound, cancellation, zeros.
    static const int16_t edges[12] = { -32768, -32767, -256, -2, -1, 0, 1, 2, 255, 256, 32766, 32767 };
    for (int i = 0; i < 12; i += 1)
    {
        int16_t a[8];
        int16_t b[8];
        for (int k = 0; k < 8; k += 1)
        {
            a[k] = edges[(i + k) % 12];
            b[k] = edges[(i * 5 + k * 3) % 12];
        }
        sm_check_pair("edge_grid", a, b);
    }

    // Deterministic pseudo-random vectors plus loop accumulation and chained ordinary calls.
    uint64_t rng = UINT64_C(0xD1B54A32D192ED03);
    __m128i arr_a[16];
    __m128i arr_b[16];
    int32_t acc_want[4] = { 0, 0, 0, 0 };
    for (int t = 0; t < 16; t += 1)
    {
        int16_t a[8];
        int16_t b[8];
        for (int k = 0; k < 8; k += 1)
        {
            rng ^= rng << 13;
            rng ^= rng >> 7;
            rng ^= rng << 17;
            a[k] = (int16_t)(uint16_t)(rng >> 16);
            b[k] = (int16_t)(uint16_t)(rng >> 32);
        }
        sm_check_pair("prng", a, b);
        memcpy(&arr_a[t], a, 16u);
        memcpy(&arr_b[t], b, 16u);
        sm_oracle_vec(a, b, want);
        for (int i = 0; i < 4; i += 1)
        {
            const uint32_t s = (uint32_t)acc_want[i] + (uint32_t)want[i];
            memcpy(&acc_want[i], &s, sizeof(s));
        }
    }
    const __m128i acc_got = sm_loop_accum(arr_a, arr_b, 16);
    sm_check_lanes("loop_accum", &acc_got, acc_want);

    int32_t w0[4];
    int32_t w1[4];
    int32_t w_sum[4];
    int16_t p0[8];
    int16_t p1[8];
    int16_t p2[8];
    memcpy(p0, &arr_a[0], 16u);
    memcpy(p1, &arr_b[0], 16u);
    memcpy(p2, &arr_a[1], 16u);
    sm_oracle_vec(p0, p1, w0);
    sm_oracle_vec(p1, p2, w1);
    for (int i = 0; i < 4; i += 1)
    {
        const uint32_t s = (uint32_t)w0[i] + (uint32_t)w1[i];
        memcpy(&w_sum[i], &s, sizeof(s));
    }
    const __m128i ord_sum = sm_call_ordinary(arr_a[0], arr_b[0], arr_a[1]);
    sm_check_lanes("call_ordinary", &ord_sum, w_sum);

    // Single evaluation checks for header, builtin, and side-effecting pointer increments.
    int counts_h[2] = { 0, 0 };
    const __m128i se_h = sm_single_eval_header(&arr_a[0], &arr_b[0], counts_h);
    sm_check_lanes("single_eval_header", &se_h, w0);
    if (counts_h[0] != 1 || counts_h[1] != 1)
    {
        fprintf(stderr, "FAIL single_eval_header counts=%d,%d\n", counts_h[0], counts_h[1]);
        sm_failures += 1;
    }

    int counts_b[2] = { 0, 0 };
    SmH8 ha0;
    SmH8 hb0;
    memcpy(&ha0, &arr_a[0], 16u);
    memcpy(&hb0, &arr_b[0], 16u);
    const SmI4 se_b = sm_single_eval_builtin(&ha0, &hb0, counts_b);
    sm_check_lanes("single_eval_builtin", &se_b, w0);
    if (counts_b[0] != 1 || counts_b[1] != 1)
    {
        fprintf(stderr, "FAIL single_eval_builtin counts=%d,%d\n", counts_b[0], counts_b[1]);
        sm_failures += 1;
    }

    const __m128i* pa = arr_a;
    const __m128i* pb = arr_b;
    const __m128i se_p = sm_single_eval_ptr(&pa, &pb);
    sm_check_lanes("single_eval_ptr", &se_p, w0);
    if (pa != arr_a + 1 || pb != arr_b + 1)
    {
        fprintf(stderr, "FAIL single_eval_ptr steps=%ld,%ld\n", (long)(pa - arr_a), (long)(pb - arr_b));
        sm_failures += 1;
    }

    const int fq = sm_feature_queries();
    if (fq != 11)
    {
        fprintf(stderr, "FAIL feature_queries=%d\n", fq);
        sm_failures += 1;
    }

    printf("sse2_madd fq=%d wrap=%08x hash=%016llx failures=%d\n",
           fq, (unsigned)sm_const_min_wrap[0], (unsigned long long)sm_checksum, sm_failures);
    return sm_failures != 0 ? 1 : 0;
}
