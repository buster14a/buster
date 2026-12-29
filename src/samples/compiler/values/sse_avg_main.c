// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <emmintrin.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef unsigned char SaV16u __attribute__((__vector_size__(16)));
typedef unsigned short SaV8u __attribute__((__vector_size__(16)));
typedef signed char SaV16s __attribute__((__vector_size__(16)));
typedef short SaV8s __attribute__((__vector_size__(16)));
typedef int SaV4i __attribute__((__vector_size__(16)));
typedef float SaV4f __attribute__((__vector_size__(16)));

extern const SaV16u sa_const_b;
extern const SaV8u sa_const_w;
extern const __m128i sa_const_m_cast;
extern const __m128i sa_const_m_lax;
extern const SaV16u sa_const_chained;
extern const int sa_const_b_max_lane;
extern const int sa_const_w_max_lane;
extern const int sa_const_p_b;
extern const int sa_const_p_w;

extern __m128i sa_mm_epu8(__m128i a, __m128i b);
extern __m128i sa_mm_epu16(__m128i a, __m128i b);
extern SaV16u sa_builtin_b(SaV16u a, SaV16u b);
extern SaV8u sa_builtin_w(SaV8u a, SaV8u b);
extern SaV16u sa_lax_b(SaV16s a, SaV4i b, SaV4f c, __m128i d);
extern SaV8u sa_lax_w(SaV8s a, SaV4i b, SaV4f c, __m128i d);
extern int sa_lane_b(SaV16u a, SaV16u b, int idx);
extern int sa_lane_w(SaV8u a, SaV8u b, int idx);
extern void sa_block_static(unsigned char* out_b, unsigned short* out_w);
extern int sa_single_eval(const __m128i* ma, const __m128i* mb, const SaV16u* ba, const SaV16u* bb, const SaV8u* wa, const SaV8u* wb, __m128i* out);
extern void sa_live_b(__m128i a, __m128i b, __m128i* out);
extern void sa_live_w(__m128i a, __m128i b, __m128i* out);
extern __m128i sa_loop_b(__m128i init, const __m128i* arr, int n);
extern __m128i sa_loop_w(__m128i init, const __m128i* arr, int n);
extern __m128i sa_spill_b(__m128i a, __m128i b);
extern __m128i sa_spill_w(__m128i a, __m128i b);

static volatile uint64_t sa_sink;

void sa_clobber(void)
{
    __m128i z = _mm_set1_epi32(0x13579BDF);
    z = _mm_xor_si128(z, _mm_set1_epi8((char)0xA5));
    sa_sink ^= (uint64_t)_mm_cvtsi128_si64(z);
}

static void print_bytes(const char* tag, const void* p)
{
    uint8_t b[16];
    memcpy(b, p, 16u);
    printf("%s:", tag);
    for (int i = 0; i < 16; i += 1)
    {
        printf(" %02x", b[i]);
    }
    printf("\n");
}

static void print_words(const char* tag, const void* p)
{
    uint16_t w[8];
    memcpy(w, p, 16u);
    printf("%s:", tag);
    for (int i = 0; i < 8; i += 1)
    {
        printf(" %04x", w[i]);
    }
    printf("\n");
}

static int check_epu8(const void* a, const void* b, const void* got)
{
    uint8_t xa[16];
    uint8_t xb[16];
    uint8_t xg[16];
    memcpy(xa, a, 16u);
    memcpy(xb, b, 16u);
    memcpy(xg, got, 16u);
    int bad = 0;
    for (int i = 0; i < 16; i += 1)
    {
        const uint32_t want = ((uint32_t)xa[i] + (uint32_t)xb[i] + 1u) >> 1;
        bad += xg[i] != want ? 1 : 0;
    }
    return bad;
}

static int check_epu16(const void* a, const void* b, const void* got)
{
    uint16_t xa[8];
    uint16_t xb[8];
    uint16_t xg[8];
    memcpy(xa, a, 16u);
    memcpy(xb, b, 16u);
    memcpy(xg, got, 16u);
    int bad = 0;
    for (int i = 0; i < 8; i += 1)
    {
        const uint32_t want = ((uint32_t)xa[i] + (uint32_t)xb[i] + 1u) >> 1;
        bad += xg[i] != want ? 1 : 0;
    }
    return bad;
}

int main(void)
{
    int bad = 0;

    // 1. Constant-evaluated objects and metadata.
    const SaV16u cb = sa_const_b;
    const SaV8u cw = sa_const_w;
    const __m128i cm1 = sa_const_m_cast;
    const __m128i cm2 = sa_const_m_lax;
    const SaV16u cc = sa_const_chained;
    print_bytes("const_b", &cb);
    print_words("const_w", &cw);
    print_bytes("const_m_cast", &cm1);
    print_words("const_m_lax", &cm2);
    print_bytes("const_chained", &cc);
    printf("const_meta: %d %d %d %d\n", sa_const_b_max_lane, sa_const_w_max_lane, sa_const_p_b, sa_const_p_w);

    unsigned char blk_b[16];
    unsigned short blk_w[8];
    sa_block_static(blk_b, blk_w);
    print_bytes("block_b", blk_b);
    print_words("block_w", blk_w);

    // 2. Direct and public header forms across all 16 byte lanes and 8 word lanes, including maxima and odd sums.
    const SaV16u b0 = { 0u, 0u, 1u, 2u, 127u, 128u, 254u, 255u, 255u, 17u, 200u, 201u, 250u, 100u, 1u, 255u };
    const SaV16u b1 = { 0u, 1u, 0u, 3u, 128u, 128u, 255u, 254u, 255u, 18u, 200u, 202u, 255u, 255u, 254u, 0u };
    const SaV16u rb = sa_builtin_b(b0, b1);
    const __m128i rmb = sa_mm_epu8((__m128i)b0, (__m128i)b1);
    bad += check_epu8(&b0, &b1, &rb);
    bad += check_epu8(&b0, &b1, &rmb);
    bad += memcmp(&rb, &cb, 16u) != 0 ? 1 : 0;
    print_bytes("rt_b", &rb);
    print_bytes("mm_b", &rmb);

    const SaV8u w0 = { 0u, 0u, 1u, 32767u, 32768u, 65534u, 65535u, 65535u };
    const SaV8u w1 = { 0u, 1u, 0u, 32768u, 32768u, 65535u, 65534u, 65535u };
    const SaV8u rw = sa_builtin_w(w0, w1);
    const __m128i rmw = sa_mm_epu16((__m128i)w0, (__m128i)w1);
    bad += check_epu16(&w0, &w1, &rw);
    bad += check_epu16(&w0, &w1, &rmw);
    bad += memcmp(&rw, &cw, 16u) != 0 ? 1 : 0;
    print_words("rt_w", &rw);
    print_words("mm_w", &rmw);

    // 3. Unsigned lane indexing (must return 255 and 65535, never negative).
    printf("lanes_b: %d %d %d %d\n", sa_lane_b(b0, b1, 0), sa_lane_b(b0, b1, 1), sa_lane_b(b0, b1, 6), sa_lane_b(b0, b1, 8));
    printf("lanes_w: %d %d %d %d\n", sa_lane_w(w0, w1, 0), sa_lane_w(w0, w1, 1), sa_lane_w(w0, w1, 5), sa_lane_w(w0, w1, 7));

    // 4. Lax 16-byte vector argument conversions.
    const SaV16u lb = sa_lax_b((SaV16s)b0, (SaV4i)b1, (SaV4f)w0, (__m128i)w1);
    const SaV8u lw = sa_lax_w((SaV8s)w0, (SaV4i)w1, (SaV4f)b0, (__m128i)b1);
    print_bytes("lax_b", &lb);
    print_words("lax_w", &lw);

    // 5. Single evaluation and unevaluated sizeof.
    const __m128i ma[2] = { (__m128i)b0, (__m128i)w0 };
    const __m128i mb[2] = { (__m128i)b1, (__m128i)w1 };
    __m128i eval_out[4];
    const int eval_code = sa_single_eval(ma, mb, &b0, &b1, &w0, &w1, eval_out);
    bad += check_epu8(&b0, &b1, &eval_out[0]);
    bad += check_epu16(&w0, &w1, &eval_out[1]);
    bad += check_epu8(&b0, &b1, &eval_out[2]);
    bad += check_epu16(&w0, &w1, &eval_out[3]);
    printf("single_eval: %d\n", eval_code);

    // 6. Both-live, same-operand, reversed-order, chained, loop-carried and call-spilled paths.
    __m128i live_b[6];
    __m128i live_w[6];
    sa_live_b((__m128i)b0, (__m128i)b1, live_b);
    sa_live_w((__m128i)w0, (__m128i)w1, live_w);
    for (int i = 0; i < 6; i += 1)
    {
        char tag[24];
        snprintf(tag, sizeof(tag), "live_b_%d", i);
        print_bytes(tag, &live_b[i]);
        snprintf(tag, sizeof(tag), "live_w_%d", i);
        print_words(tag, &live_w[i]);
    }

    const __m128i seq[4] = { (__m128i)b0, (__m128i)b1, (__m128i)w0, (__m128i)w1 };
    const __m128i loop_b = sa_loop_b((__m128i)b1, seq, 4);
    const __m128i loop_w = sa_loop_w((__m128i)w1, seq, 4);
    const __m128i spill_b = sa_spill_b((__m128i)b0, (__m128i)b1);
    const __m128i spill_w = sa_spill_w((__m128i)w0, (__m128i)w1);
    print_bytes("loop_b", &loop_b);
    print_words("loop_w", &loop_w);
    print_bytes("spill_b", &spill_b);
    print_words("spill_w", &spill_w);

    // 7. Sweep every byte pair at boundary values across all 16 byte lanes and 8 word lanes.
    static const uint8_t b_vals[8] = { 0u, 1u, 2u, 127u, 128u, 253u, 254u, 255u };
    static const uint16_t w_vals[8] = { 0u, 1u, 2u, 32767u, 32768u, 65533u, 65534u, 65535u };
    for (int i = 0; i < 8; i += 1)
    {
        for (int j = 0; j < 8; j += 1)
        {
            uint8_t ta[16];
            uint8_t tb[16];
            uint16_t ua[8];
            uint16_t ub[8];
            for (int k = 0; k < 16; k += 1)
            {
                ta[k] = b_vals[(i + k) & 7];
                tb[k] = b_vals[(j + (k >> 1)) & 7];
            }
            for (int k = 0; k < 8; k += 1)
            {
                ua[k] = w_vals[(i + k) & 7];
                ub[k] = w_vals[(j + k * 3) & 7];
            }
            __m128i va;
            __m128i vb;
            memcpy(&va, ta, 16u);
            memcpy(&vb, tb, 16u);
            const __m128i gb = sa_mm_epu8(va, vb);
            bad += check_epu8(ta, tb, &gb);
            memcpy(&va, ua, 16u);
            memcpy(&vb, ub, 16u);
            const __m128i gw = sa_mm_epu16(va, vb);
            bad += check_epu16(ua, ub, &gw);
        }
    }
    printf("bad: %d\n", bad);
    return bad != 0 ? 1 : 0;
}
