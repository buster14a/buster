// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Track-2 (T1-T5) correctness, legality guard-page, and benchmark harness (#5521 M0.1, #4967-#4971).
// Always compiled by CI clang -O2 -march=znver5 and linked against:
//   - track2_plain.o (+ optional track2_plain_nofma.o when -DBUSTER_T2_HAVE_NOFMA=1)
//   - track2_legality.o (compiled by the compiler under test)
//   - track2_c17_static.o (when -DBUSTER_T2_HAVE_C17_STATIC=1; Wavefront #5531 fixed in #5533)
//   - track2_hand.o + track2_hand_nofma.o (CI clang -O3 -march=znver5 ceiling references)
// Usage:
//   track2_harness list
//   track2_harness check
//   track2_harness bench CASE [REPS]        (runs compiler-under-test implementation)
//   track2_harness bench-hand CASE [REPS]   (runs AVX-512 hand ceiling implementation)
#define _GNU_SOURCE
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "track2.h"

#ifndef BUSTER_T2_HAVE_NOFMA
#define BUSTER_T2_HAVE_NOFMA 1
#endif

#ifndef BUSTER_T2_HAVE_C17_STATIC
#define BUSTER_T2_HAVE_C17_STATIC 1
#endif

static uint64_t g_t2_rng = UINT64_C(0x9E3779B97F4A7C15);
static volatile uint64_t g_t2_sink;

static uint64_t t2_rng(void)
{
    uint64_t x = g_t2_rng;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    g_t2_rng = x;
    return x * UINT64_C(0x2545F4914F6CDD1D);
}

static void* t2_pages(size_t bytes)
{
    const size_t rounded = (bytes + 4095u) & ~(size_t)4095u;
    void* const p = aligned_alloc(4096u, rounded > 0u ? rounded : 4096u);
    if (p == NULL)
    {
        abort();
    }
    memset(p, 0, rounded > 0u ? rounded : 4096u);
    return p;
}

static void t2_fill_bytes(void* p, size_t bytes)
{
    uint8_t* const q = (uint8_t*)p;
    for (size_t i = 0; i < bytes; i += 1)
    {
        q[i] = (uint8_t)(t2_rng() >> 56);
    }
}

static void t2_build_ieee_crc_table(uint32_t table[256])
{
    for (uint32_t i = 0; i < 256u; i += 1u)
    {
        uint32_t x = i;
        for (int bit = 0; bit < 8; bit += 1)
        {
            x = (x >> 1) ^ (0xEDB88320u & (0u - (x & 1u)));
        }
        table[i] = x;
    }
}

static uint64_t t2_fnv(uint64_t h, const void* p, size_t bytes)
{
    const uint8_t* const b = (const uint8_t*)p;
    for (size_t i = 0; i < bytes; i += 1)
    {
        h = (h ^ b[i]) * UINT64_C(0x100000001B3);
    }
    return h;
}

static double t2_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (double)ts.tv_sec + 1e-9 * (double)ts.tv_nsec;
}

// Reference strict scalar evaluators inside harness (always compiled -O2 by CI clang, with no contraction).
#pragma STDC FP_CONTRACT OFF
static void t2_ref_matmul_f32_nofma(size_t n, const float* a, const float* b, float* c)
{
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t j = 0; j < n; j += 1)
        {
            float s = 0.0f;
            for (size_t k = 0; k < n; k += 1)
            {
                s += a[i * n + k] * b[k * n + j];
            }
            c[i * n + j] = s;
        }
    }
}

static void t2_ref_matmul_f64_nofma(size_t n, const double* a, const double* b, double* c)
{
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t j = 0; j < n; j += 1)
        {
            double s = 0.0;
            for (size_t k = 0; k < n; k += 1)
            {
                s += a[i * n + k] * b[k * n + j];
            }
            c[i * n + j] = s;
        }
    }
}

static void t2_ref_fir_f32_nofma(float* y, const float* x, const float* h, size_t outputs, size_t taps)
{
    for (size_t i = 0; i < outputs; i += 1)
    {
        float s = 0.0f;
        for (size_t j = 0; j < taps; j += 1)
        {
            s += h[j] * x[i + j];
        }
        y[i] = s;
    }
}
#pragma STDC FP_CONTRACT DEFAULT

static size_t t2_ref_compact_u8(uint8_t* out, const uint8_t* in, size_t n, uint8_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

static size_t t2_ref_compact_u32(uint32_t* out, const uint32_t* in, size_t n, uint32_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

static size_t t2_ref_compact_u64(uint64_t* out, const uint64_t* in, size_t n, uint64_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

static void t2_ref_lut(uint8_t* out, const uint8_t* in, const uint8_t* tbl, uint8_t mask, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = tbl[in[i] & mask];
    }
}

static uint32_t t2_ref_crc_raw(const uint32_t* tbl, uint32_t crc, const uint8_t* p, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        crc = tbl[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

// Check a guard-page child process that must exit cleanly with status 0.
typedef int (*WfGuardFn)(uint8_t* map, size_t page);

static bool t2_run_guard_probe(const char* name, WfGuardFn fn)
{
    bool ok = false;
    const size_t page = 4096u;
    uint8_t* const map = (uint8_t*)mmap(NULL, 2u * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map != MAP_FAILED)
    {
        if (mprotect(map + page, page, PROT_NONE) == 0)
        {
            memset(map, 0, page);
            const pid_t pid = fork();
            if (pid == 0)
            {
                const int rc = fn(map, page);
                _exit(rc);
            }
            if (pid > 0)
            {
                int status = 0;
                if (waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0)
                {
                    ok = true;
                }
                else
                {
                    fprintf(stderr, "FAIL guard probe %s (status=0x%x)\n", name, status);
                }
            }
        }
        munmap(map, 2u * page);
    }
    return ok;
}

static int t2_probe_compact_u8_page(uint8_t* map, size_t page)
{
    uint8_t in[64];
    for (unsigned i = 0; i < 64u; i += 1u)
    {
        in[i] = (i % 13u == 0u) ? (uint8_t)i : (uint8_t)(200u + (i & 31u));
    }
    // 5 kept elements (0, 13, 26, 39, 52) at end of page.
    uint8_t* const out = map + page - 5u;
    const size_t k = plain_compact_u8(out, in, 64u, 100u);
    return (k == 5u && out[0] == 0u && out[4] == 52u) ? 0 : 1;
}

static int t2_probe_compact_u32_page(uint8_t* map, size_t page)
{
    uint32_t in[16];
    for (unsigned i = 0; i < 16u; i += 1u)
    {
        in[i] = (i % 5u == 0u) ? i : (1000u + i);
    }
    in[15] = 2000u;
    uint32_t* const out = (uint32_t*)(map + page - 3u * sizeof(uint32_t));
    const size_t k = naive_compact(out, in, 16u, 100u);
    return (k == 3u && out[0] == 0u && out[1] == 5u && out[2] == 10u) ? 0 : 1;
}

static int t2_probe_compact_u64_page(uint8_t* map, size_t page)
{
    uint64_t in[16];
    for (unsigned i = 0; i < 16u; i += 1u)
    {
        in[i] = (i % 7u == 0u) ? i : (1000u + i);
    }
    uint64_t* const out = (uint64_t*)(map + page - 3u * sizeof(uint64_t));
    const size_t k = plain_compact_u64(out, in, 16u, 100u);
    return (k == 3u && out[0] == 0u && out[1] == 7u && out[2] == 14u) ? 0 : 1;
}

static int t2_probe_find_bounded_page(uint8_t* map, size_t page)
{
    memset(map, 'a', page);
    uint8_t* const p = map + page - 16u;
    p[3] = 'z';
    const size_t r1 = naive_find(p, 4096u, 'z');
    const size_t r2 = t3_find_u8_bounded(p, 4096u, 'z');
    const size_t r3 = best_find(p, 4096u, 'z');
    const size_t r4 = best_find_x4(p, 4096u, 'z');
    return (r1 == 3u && r2 == 3u && r3 == 3u && r4 == 3u) ? 0 : 1;
}

static int t2_probe_find_sentinel_page(uint8_t* map, size_t page)
{
    memset(map, 'a', page);
    uint8_t* const p = map + page - 16u;
    p[5] = 'z';
    const size_t r = t3_find_u8_sentinel(p, 'z');
    return r == 5u ? 0 : 1;
}

// T4 unknown-extent negative probe: table is 1 byte at end of page before PROT_NONE, in[] is all 0s.
static int t2_probe_t4_unknown_extent_page(uint8_t* map, size_t page)
{
    uint8_t* const tbl = map + page - 1u;
    tbl[0] = 0x5Au;
    uint8_t in[128];
    uint8_t out1[128];
    uint8_t out2[128];
    memset(in, 0, sizeof(in));
    memset(out1, 0, sizeof(out1));
    memset(out2, 0, sizeof(out2));
    t4_lut256_decayed_param(out1, in, tbl, sizeof(in));
    t4_lut256_unknown_ptr(out2, in, tbl, sizeof(in));
    int ok = 0;
    for (size_t i = 0; i < sizeof(in); i += 1)
    {
        if (out1[i] != 0x5Au || out2[i] != 0x5Au)
        {
            ok = 1;
        }
    }
    return ok;
}

// T5 unknown-extent negative probe: 1-entry table at end of page before PROT_NONE; inputs force index 0 only.
static int t2_probe_t5_unknown_extent_page(uint8_t* map, size_t page)
{
    uint32_t* const tbl = (uint32_t*)(map + page - sizeof(uint32_t));
    tbl[0] = 0u;
    uint8_t in[128];
    // Start crc = 0xffffffffu. Step 0: a[0]=0xff -> idx 0 -> tbl[0]=0 -> c=0x00ffffffu.
    // Step 1..3: a[i]=0xff -> idx 0 -> c shifts 0xff out. Step 4+: a[i]=0 -> idx 0 -> c=0.
    memset(in, 0, sizeof(in));
    in[0] = 0xffu;
    in[1] = 0xffu;
    in[2] = 0xffu;
    in[3] = 0xffu;
    const uint32_t r = t5_crc_unknown_ptr(in, sizeof(in), tbl);
    return r == 0xffffffffu ? 0 : 1;
}

static bool t2_check_t1(void)
{
    bool ok = true;
    // Small n <= 16, odd n, NaN, -0.0, and non-restrict overlap checks.
    static const size_t small_ns[] = { 0u, 1u, 3u, 7u, 15u, 16u, 33u };
    for (size_t si = 0; si < sizeof(small_ns) / sizeof(small_ns[0]) && ok; si += 1)
    {
        const size_t n = small_ns[si];
        const size_t cnt = n * n > 0u ? n * n : 1u;
        float* const a = (float*)t2_pages(cnt * sizeof(float));
        float* const b = (float*)t2_pages(cnt * sizeof(float));
        float* const c0 = (float*)t2_pages(cnt * sizeof(float));
        float* const c1 = (float*)t2_pages(cnt * sizeof(float));
        for (size_t i = 0; i < n * n; i += 1)
        {
            a[i] = (float)((int32_t)(t2_rng() >> 44) - (1 << 19)) / 65536.0f;
            b[i] = (float)((int32_t)(t2_rng() >> 44) - (1 << 19)) / 65536.0f;
        }
        if (n >= 3u)
        {
            a[0] = -0.0f;
            b[0] = 0.0f;
            a[1] = NAN;
        }
        plain_matmul_f32(n, a, b, c0);
        hand_matmul_f32(n, a, b, c1, 16u);
        for (size_t i = 0; i < n * n; i += 1)
        {
            if (isnan(c0[i]) && isnan(c1[i]))
            {
                continue;
            }
            if (memcmp(&c0[i], &c1[i], sizeof(float)) != 0)
            {
                // Allow exact nofma match when compiler under test did not contract FMA (e.g. Wavefront -O0 or -ffp-contract=off).
                float* const cref = (float*)t2_pages(cnt * sizeof(float));
                t2_ref_matmul_f32_nofma(n, a, b, cref);
                if (!(isnan(cref[i]) && isnan(c0[i])) && memcmp(&c0[i], &cref[i], sizeof(float)) != 0)
                {
                    fprintf(stderr, "FAIL T1 matmul_f32 n=%zu idx=%zu\n", n, i);
                    ok = false;
                }
                free(cref);
                if (!ok)
                {
                    break;
                }
            }
        }
        // Non-restrict overlap test: c aliases a (c == a) must match strict scalar overlap order!
        if (ok && n == 15u)
        {
            float* const ov0 = (float*)t2_pages(cnt * sizeof(float));
            float* const ov1 = (float*)t2_pages(cnt * sizeof(float));
            // Keep values finite (no NaN at index 1) and exact binary fractions so FMA == no-FMA.
            for (size_t i = 0; i < n * n; i += 1)
            {
                a[i] = (float)((int32_t)(i % 7u) - 3) * 0.25f;
                b[i] = (float)((int32_t)(i % 5u) - 2) * 0.5f;
            }
            memcpy(ov0, a, cnt * sizeof(float));
            memcpy(ov1, a, cnt * sizeof(float));
            t2_ref_matmul_f32_nofma(n, ov0, b, ov0);
            t1_matmul_f32_norestrict(n, ov1, b, ov1);
            if (memcmp(ov0, ov1, cnt * sizeof(float)) != 0)
            {
                fprintf(stderr, "FAIL T1 matmul_f32_norestrict overlap c==a\n");
                ok = false;
            }
            free(ov0);
            free(ov1);
        }
        free(a);
        free(b);
        free(c0);
        free(c1);
    }
    // Non-restrict FIR overlap test: y = x + 1 (true loop-carried dependence!)
    if (ok)
    {
        float x0[256];
        float x1[256];
        float h[16];
        for (size_t i = 0; i < 256u; i += 1)
        {
            x0[i] = (float)((int32_t)(i % 5u) - 2) * 0.25f;
        }
        for (size_t j = 0; j < 16u; j += 1)
        {
            h[j] = (j == 0u || j == 1u) ? 0.5f : 0.0f;
        }
        memcpy(x1, x0, sizeof(x0));
        t2_ref_fir_f32_nofma(x0 + 1, x0, h, 200u, 16u);
        t1_fir_f32_norestrict(x1 + 1, x1, h, 200u, 16u);
        if (memcmp(x0, x1, sizeof(x0)) != 0)
        {
            fprintf(stderr, "FAIL T1 fir_f32_norestrict overlap y=x+1\n");
            ok = false;
        }
    }
    // Non-restrict double matmul overlap test: c == b.
    if (ok)
    {
        const size_t n = 12u;
        double a[144];
        double b0[144];
        double b1[144];
        for (size_t i = 0; i < 144u; i += 1)
        {
            a[i] = (double)((int32_t)(i % 5u) - 2) * 0.25;
            b0[i] = (double)((int32_t)(i % 7u) - 3) * 0.5;
        }
        memcpy(b1, b0, sizeof(b0));
        t2_ref_matmul_f64_nofma(n, a, b0, b0);
        t1_matmul_f64_norestrict(n, a, b1, b1);
        if (memcmp(b0, b1, sizeof(b0)) != 0)
        {
            fprintf(stderr, "FAIL T1 matmul_f64_norestrict overlap c==b\n");
            ok = false;
        }
    }
#if BUSTER_T2_HAVE_NOFMA
    if (ok)
    {
        const size_t n = 48u;
        float* const a = (float*)t2_pages(n * n * sizeof(float));
        float* const b = (float*)t2_pages(n * n * sizeof(float));
        float* const c0 = (float*)t2_pages(n * n * sizeof(float));
        float* const c1 = (float*)t2_pages(n * n * sizeof(float));
        for (size_t i = 0; i < n * n; i += 1)
        {
            a[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 1048576.0f;
            b[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 1048576.0f;
        }
        plain_matmul_f32_nofma(n, a, b, c0);
        hand_matmul_f32_nofma(n, a, b, c1, 32u);
        if (memcmp(c0, c1, n * n * sizeof(float)) != 0)
        {
            fprintf(stderr, "FAIL T1 matmul_f32_nofma bit-equality vs hand_nofma\n");
            ok = false;
        }
        free(a);
        free(b);
        free(c0);
        free(c1);
    }
    if (ok)
    {
        const size_t n = 48u;
        double* const a = (double*)t2_pages(n * n * sizeof(double));
        double* const b = (double*)t2_pages(n * n * sizeof(double));
        double* const c0 = (double*)t2_pages(n * n * sizeof(double));
        double* const c1 = (double*)t2_pages(n * n * sizeof(double));
        for (size_t i = 0; i < n * n; i += 1)
        {
            a[i] = (double)((int64_t)(t2_rng() >> 11) - (INT64_C(1) << 52)) / 4503599627370496.0;
            b[i] = (double)((int64_t)(t2_rng() >> 11) - (INT64_C(1) << 52)) / 4503599627370496.0;
        }
        plain_matmul_f64_nofma(n, a, b, c0);
        hand_matmul_f64_nofma(n, a, b, c1, 32u);
        if (memcmp(c0, c1, n * n * sizeof(double)) != 0)
        {
            fprintf(stderr, "FAIL T1 matmul_f64_nofma bit-equality vs hand_nofma\n");
            ok = false;
        }
        free(a);
        free(b);
        free(c0);
        free(c1);
    }
    if (ok)
    {
        const size_t outputs = 512u;
        const size_t taps = 32u;
        float* const x = (float*)t2_pages((outputs + taps) * sizeof(float));
        float* const h = (float*)t2_pages(taps * sizeof(float));
        float* const y0 = (float*)t2_pages(outputs * sizeof(float));
        float* const y1 = (float*)t2_pages(outputs * sizeof(float));
        for (size_t i = 0; i < outputs + taps; i += 1)
        {
            x[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 1048576.0f;
        }
        for (size_t i = 0; i < taps; i += 1)
        {
            h[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 8388608.0f;
        }
        plain_fir_f32_nofma(y0, x, h, outputs, taps);
        hand_fir_f32_nofma(y1, x, h, outputs, taps);
        if (memcmp(y0, y1, outputs * sizeof(float)) != 0)
        {
            fprintf(stderr, "FAIL T1 fir_f32_nofma bit-equality vs hand_nofma\n");
            ok = false;
        }
        free(x);
        free(h);
        free(y0);
        free(y1);
    }
#endif
    return ok;
}

static bool t2_check_t2(void)
{
    bool ok = true;
    enum { BUSTER_CHK_N = 1024 };
    uint8_t in8[BUSTER_CHK_N + 4];
    uint8_t out8a[BUSTER_CHK_N + 4];
    uint8_t out8b[BUSTER_CHK_N + 4];
    uint32_t in32[BUSTER_CHK_N + 4];
    uint32_t out32a[BUSTER_CHK_N + 4];
    uint32_t out32b[BUSTER_CHK_N + 4];
    uint64_t in64[BUSTER_CHK_N + 4];
    uint64_t out64a[BUSTER_CHK_N + 4];
    uint64_t out64b[BUSTER_CHK_N + 4];

    t2_fill_bytes(in8, sizeof(in8));
    t2_fill_bytes(in32, sizeof(in32));
    t2_fill_bytes(in64, sizeof(in64));

    // Disjoint checks against hand AVX-512.
    const size_t k8 = plain_compact_u8(out8a, in8, BUSTER_CHK_N, 128u);
    if (hand_compact_u8(out8b, in8, BUSTER_CHK_N, 128u) != k8 || memcmp(out8a, out8b, k8) != 0)
    {
        fprintf(stderr, "FAIL T2 plain_compact_u8\n");
        ok = false;
    }
    const size_t k32 = naive_compact(out32a, in32, BUSTER_CHK_N, 0x80000000u);
    if (best_compact_masked(out32b, in32, BUSTER_CHK_N, 0x80000000u) != k32 ||
        memcmp(out32a, out32b, k32 * sizeof(uint32_t)) != 0 ||
        naive_compact_branchless(out32b, in32, BUSTER_CHK_N, 0x80000000u) != k32 ||
        memcmp(out32a, out32b, k32 * sizeof(uint32_t)) != 0)
    {
        fprintf(stderr, "FAIL T2 naive_compact u32\n");
        ok = false;
    }
    const size_t k64 = plain_compact_u64(out64a, in64, BUSTER_CHK_N, UINT64_C(0x8000000000000000));
    if (hand_compact_u64(out64b, in64, BUSTER_CHK_N, UINT64_C(0x8000000000000000)) != k64 ||
        memcmp(out64a, out64b, k64 * sizeof(uint64_t)) != 0)
    {
        fprintf(stderr, "FAIL T2 plain_compact_u64\n");
        ok = false;
    }

    // In-place (out == in) and overlapping (out = in + 1) non-restrict checks.
    if (ok)
    {
        memcpy(out8a, in8, sizeof(in8));
        memcpy(out8b, in8, sizeof(in8));
        const size_t ka = t2_ref_compact_u8(out8a, out8a, BUSTER_CHK_N, 128u);
        const size_t kb = t2_compact_u8_norestrict(out8b, out8b, BUSTER_CHK_N, 128u);
        if (ka != kb || memcmp(out8a, out8b, ka) != 0)
        {
            fprintf(stderr, "FAIL T2 u8 in-place\n");
            ok = false;
        }
        memcpy(out8a, in8, sizeof(in8));
        memcpy(out8b, in8, sizeof(in8));
        const size_t oa = t2_ref_compact_u8(out8a + 1, out8a, BUSTER_CHK_N, 200u);
        const size_t ob = t2_compact_u8_norestrict(out8b + 1, out8b, BUSTER_CHK_N, 200u);
        if (oa != ob || memcmp(out8a, out8b, BUSTER_CHK_N + 1u) != 0)
        {
            fprintf(stderr, "FAIL T2 u8 overlap out=in+1\n");
            ok = false;
        }

        memcpy(out32a, in32, sizeof(in32));
        memcpy(out32b, in32, sizeof(in32));
        if (t2_ref_compact_u32(out32a, out32a, BUSTER_CHK_N, 0x80000000u) !=
                t2_compact_u32_norestrict(out32b, out32b, BUSTER_CHK_N, 0x80000000u) ||
            memcmp(out32a, out32b, BUSTER_CHK_N * sizeof(uint32_t)) != 0)
        {
            fprintf(stderr, "FAIL T2 u32 in-place\n");
            ok = false;
        }
        memcpy(out32a, in32, sizeof(in32));
        memcpy(out32b, in32, sizeof(in32));
        if (t2_ref_compact_u32(out32a + 1, out32a, BUSTER_CHK_N, 0xC0000000u) !=
                t2_compact_u32_norestrict(out32b + 1, out32b, BUSTER_CHK_N, 0xC0000000u) ||
            memcmp(out32a, out32b, (BUSTER_CHK_N + 1u) * sizeof(uint32_t)) != 0)
        {
            fprintf(stderr, "FAIL T2 u32 overlap out=in+1\n");
            ok = false;
        }

        memcpy(out64a, in64, sizeof(in64));
        memcpy(out64b, in64, sizeof(in64));
        if (t2_ref_compact_u64(out64a, out64a, BUSTER_CHK_N, UINT64_C(0x8000000000000000)) !=
                t2_compact_u64_norestrict(out64b, out64b, BUSTER_CHK_N, UINT64_C(0x8000000000000000)) ||
            memcmp(out64a, out64b, BUSTER_CHK_N * sizeof(uint64_t)) != 0)
        {
            fprintf(stderr, "FAIL T2 u64 in-place\n");
            ok = false;
        }
        memcpy(out64a, in64, sizeof(in64));
        memcpy(out64b, in64, sizeof(in64));
        if (t2_ref_compact_u64(out64a + 1, out64a, BUSTER_CHK_N, UINT64_C(0xC000000000000000)) !=
                t2_compact_u64_norestrict(out64b + 1, out64b, BUSTER_CHK_N, UINT64_C(0xC000000000000000)) ||
            memcmp(out64a, out64b, (BUSTER_CHK_N + 1u) * sizeof(uint64_t)) != 0)
        {
            fprintf(stderr, "FAIL T2 u64 overlap out=in+1\n");
            ok = false;
        }
    }
    if (ok)
    {
        ok = t2_run_guard_probe("T2_compact_u8_end_of_page", t2_probe_compact_u8_page) &&
             t2_run_guard_probe("T2_compact_u32_end_of_page", t2_probe_compact_u32_page) &&
             t2_run_guard_probe("T2_compact_u64_end_of_page", t2_probe_compact_u64_page);
    }
    return ok;
}

static bool t2_check_t3(void)
{
    bool ok = true;
    uint8_t* const buf = (uint8_t*)t2_pages(8192u);
    static const size_t hits[] = { 7u, 15u, 31u, 63u, 127u, 255u, 1023u, 4095u };
    for (size_t off = 0; off < 64u && ok; off += 13u)
    {
        uint8_t* const p = buf + off;
        for (size_t hi = 0; hi < sizeof(hits) / sizeof(hits[0]); hi += 1)
        {
            memset(buf, 'a', 8192u);
            p[hits[hi]] = 'z';
            if (naive_find(p, 5000u, 'z') != hits[hi] ||
                t3_find_u8_bounded(p, 5000u, 'z') != hits[hi] ||
                t3_find_u8_bounded(p, hits[hi], 'z') != hits[hi] ||
                t3_find_u8_bounded(p, 0u, 'z') != 0u ||
                t3_find_u8_sentinel(p, 'z') != hits[hi] ||
                best_find(p, 5000u, 'z') != hits[hi] ||
                best_find_x4(p, 5000u, 'z') != hits[hi])
            {
                fprintf(stderr, "FAIL T3 find off=%zu hit=%zu\n", off, hits[hi]);
                ok = false;
                break;
            }
        }
    }
    free(buf);
    if (ok)
    {
        ok = t2_run_guard_probe("T3_find_bounded_end_of_page", t2_probe_find_bounded_page) &&
             t2_run_guard_probe("T3_find_sentinel_end_of_page", t2_probe_find_sentinel_page);
    }
    return ok;
}

static bool t2_check_t4(void)
{
    bool ok = true;
    enum { BUSTER_L4_N = 4096 };
    uint8_t in[BUSTER_L4_N + 4];
    uint8_t out_a[BUSTER_L4_N + 4];
    uint8_t out_b[BUSTER_L4_N + 4];
    uint8_t tbl16[16];
    uint8_t tbl64[64];
    uint8_t tbl256[256];
    t2_fill_bytes(in, sizeof(in));
    t2_fill_bytes(tbl16, sizeof(tbl16));
    t2_fill_bytes(tbl64, sizeof(tbl64));
    t2_fill_bytes(tbl256, sizeof(tbl256));

    // Historical plain_lut64, plain_lut256, naive_lut16 vs hand.
    naive_lut16(out_a, in, BUSTER_L4_N);
    best_lut16(out_b, in, BUSTER_L4_N);
    if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
    {
        fprintf(stderr, "FAIL T4 naive_lut16\n");
        ok = false;
    }
    plain_lut64(out_a, in, tbl64, BUSTER_L4_N);
    hand_lut64(out_b, in, tbl64, BUSTER_L4_N);
    if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
    {
        fprintf(stderr, "FAIL T4 plain_lut64\n");
        ok = false;
    }
    plain_lut256(out_a, in, tbl256, BUSTER_L4_N);
    hand_lut256(out_b, in, tbl256, BUSTER_L4_N);
    if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
    {
        fprintf(stderr, "FAIL T4 plain_lut256\n");
        ok = false;
    }

    // Known-size ptr-to-array + static array objects + non-restrict overlap out = in + 1 (rule 5).
    if (ok)
    {
        t4_lut16_ptr_arr(out_a, in, (const uint8_t (*)[16])tbl16, BUSTER_L4_N);
        t2_ref_lut(out_b, in, tbl16, 15u, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
        {
            fprintf(stderr, "FAIL T4 ptr_arr16\n");
            ok = false;
        }
        t4_lut64_ptr_arr(out_a, in, (const uint8_t (*)[64])tbl64, BUSTER_L4_N);
        t2_ref_lut(out_b, in, tbl64, 63u, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
        {
            fprintf(stderr, "FAIL T4 ptr_arr64\n");
            ok = false;
        }
        t4_lut256_ptr_arr(out_a, in, (const uint8_t (*)[256])tbl256, BUSTER_L4_N);
        t2_ref_lut(out_b, in, tbl256, 255u, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
        {
            fprintf(stderr, "FAIL T4 ptr_arr256\n");
            ok = false;
        }
        // Static-object LUT sanity check against deterministic calls.
        t4_lut16_static_obj(out_a, in, BUSTER_L4_N);
        t4_lut64_static_obj(out_a, in, BUSTER_L4_N);
        t4_lut256_static_obj(out_a, in, BUSTER_L4_N);

        // Rule 5 overlap: out = in + 1 with immutable disjoint table!
        memcpy(out_a, in, sizeof(in));
        memcpy(out_b, in, sizeof(in));
        t2_ref_lut(out_a + 1, out_a, tbl256, 255u, BUSTER_L4_N);
        t4_lut256_norestrict(out_b + 1, out_b, tbl256, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N + 1u) != 0)
        {
            fprintf(stderr, "FAIL T4 lut256 overlap out=in+1\n");
            ok = false;
        }
        memcpy(out_a, in, sizeof(in));
        memcpy(out_b, in, sizeof(in));
        t2_ref_lut(out_a + 1, out_a, tbl64, 63u, BUSTER_L4_N);
        t4_lut64_norestrict(out_b + 1, out_b, tbl64, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N + 1u) != 0)
        {
            fprintf(stderr, "FAIL T4 lut64 overlap out=in+1\n");
            ok = false;
        }
        memcpy(out_a, in, sizeof(in));
        memcpy(out_b, in, sizeof(in));
        t2_ref_lut(out_a + 1, out_a, tbl16, 15u, BUSTER_L4_N);
        t4_lut16_norestrict(out_b + 1, out_b, tbl16, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N + 1u) != 0)
        {
            fprintf(stderr, "FAIL T4 lut16 overlap out=in+1\n");
            ok = false;
        }
    }
#if BUSTER_T2_HAVE_C17_STATIC
    if (ok)
    {
        t4_lut16_c17_static(out_a, in, tbl16, BUSTER_L4_N);
        t2_ref_lut(out_b, in, tbl16, 15u, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
        {
            fprintf(stderr, "FAIL T4 c17_static16\n");
            ok = false;
        }
        t4_lut64_c17_static(out_a, in, tbl64, BUSTER_L4_N);
        t2_ref_lut(out_b, in, tbl64, 63u, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
        {
            fprintf(stderr, "FAIL T4 c17_static64\n");
            ok = false;
        }
        t4_lut256_c17_static(out_a, in, tbl256, BUSTER_L4_N);
        t2_ref_lut(out_b, in, tbl256, 255u, BUSTER_L4_N);
        if (memcmp(out_a, out_b, BUSTER_L4_N) != 0)
        {
            fprintf(stderr, "FAIL T4 c17_static256\n");
            ok = false;
        }
    }
#endif
    if (ok)
    {
        ok = t2_run_guard_probe("T4_unknown_extent_end_of_page", t2_probe_t4_unknown_extent_page);
    }
    return ok;
}

static bool t2_check_t5(void)
{
    bool ok = hand_crc_constants_ok() != 0;
    if (!ok)
    {
        fprintf(stderr, "FAIL T5 hand_crc_constants_ok\n");
    }
    uint32_t ieee_tbl[256];
    uint32_t bad_tbl[256];
    t2_build_ieee_crc_table(ieee_tbl);
    for (uint32_t i = 0; i < 256u; i += 1u)
    {
        bad_tbl[i] = ieee_tbl[i] ^ (i & 1u);
    }
    uint8_t* const p = (uint8_t*)t2_pages(65536u);
    t2_fill_bytes(p, 65536u);

    for (size_t n = 0; n <= 520u && ok; n += 1)
    {
        const uint32_t s = (uint32_t)t2_rng();
        const uint32_t ref = t2_ref_crc_raw(ieee_tbl, s, p + (n & 7u), n);
        if (plain_crc(ieee_tbl, s, p + (n & 7u), n) != ref ||
            naive_crc(ieee_tbl, s, p + (n & 7u), n) != ref ||
            hand_crc(ieee_tbl, s, p + (n & 7u), n) != ref ||
            t5_crc_const_table(p + (n & 7u), n, s) != ref ||
            t5_crc_ptr_arr256((const uint32_t (*)[256])ieee_tbl, s, p + (n & 7u), n) != ref)
        {
            fprintf(stderr, "FAIL T5 standard CRC n=%zu\n", n);
            ok = false;
        }
    }
    if (ok)
    {
        // Visible runtime array object: both valid IEEE table AND u[i] = t[i] ^ (i & 1) counterexample!
        memcpy(g_t5_runtime_crc_tbl, ieee_tbl, sizeof(ieee_tbl));
        if (t5_crc_visible_runtime_obj(0xFFFFFFFFu, p, 4096u) != t2_ref_crc_raw(ieee_tbl, 0xFFFFFFFFu, p, 4096u))
        {
            fprintf(stderr, "FAIL T5 visible_runtime_obj IEEE\n");
            ok = false;
        }
        memcpy(g_t5_runtime_crc_tbl, bad_tbl, sizeof(bad_tbl));
        if (t5_crc_visible_runtime_obj(0xFFFFFFFFu, p, 4096u) != t2_ref_crc_raw(bad_tbl, 0xFFFFFFFFu, p, 4096u) ||
            t5_crc_ptr_arr256((const uint32_t (*)[256])bad_tbl, 0xFFFFFFFFu, p, 4096u) != t2_ref_crc_raw(bad_tbl, 0xFFFFFFFFu, p, 4096u))
        {
            fprintf(stderr, "FAIL T5 counterexample u[i]=t[i]^(i&1)\n");
            ok = false;
        }
        if (t5_crc_unknown_ptr(p, 4096u, ieee_tbl) != ~t2_ref_crc_raw(ieee_tbl, 0xFFFFFFFFu, p, 4096u))
        {
            fprintf(stderr, "FAIL T5 unknown_ptr\n");
            ok = false;
        }
    }
#if BUSTER_T2_HAVE_C17_STATIC
    if (ok)
    {
        if (t5_crc_c17_static256(ieee_tbl, 0xFFFFFFFFu, p, 4096u) != t2_ref_crc_raw(ieee_tbl, 0xFFFFFFFFu, p, 4096u) ||
            t5_crc_c17_static256(bad_tbl, 0xFFFFFFFFu, p, 4096u) != t2_ref_crc_raw(bad_tbl, 0xFFFFFFFFu, p, 4096u))
        {
            fprintf(stderr, "FAIL T5 c17_static256\n");
            ok = false;
        }
    }
#endif
    free(p);
    if (ok)
    {
        ok = t2_run_guard_probe("T5_unknown_extent_end_of_page", t2_probe_t5_unknown_extent_page);
    }
    return ok;
}

typedef struct WfT2Case WfT2Case;
struct WfT2Case
{
    const char* name;
    const char* track;
    uint64_t default_reps;
};

static const WfT2Case g_t2_cases[] = {
    { "t1_matmul_f32_480", "T1", 2u },
    { "t1_matmul_f64_480", "T1", 2u },
    { "t1_matvec_f32_480", "T1", 200u },
    { "t1_fir_f32_taps64", "T1", 400u },
    { "t2_compact_u8_50", "T2", 200u },
    { "t2_compact_u32_50", "T2", 200u },
    { "t2_compact_u64_50", "T2", 200u },
    { "t3_find_u8_1023", "T3", 40000u },
    { "t3_find_u8_4095", "T3", 10000u },
    { "t4_lut16_4096", "T4", 4000u },
    { "t4_lut64_4096", "T4", 4000u },
    { "t4_lut256_4096", "T4", 4000u },
    { "t5_crc_const_4096", "T5", 2000u },
    { "t5_crc_runtime_4096", "T5", 2000u },
};

#define BUSTER_T2_CASE_COUNT (sizeof(g_t2_cases) / sizeof(g_t2_cases[0]))

static bool t2_run_bench_case(const char* name, uint64_t req_reps, bool use_hand)
{
    bool ok = false;
    uint64_t reps = req_reps;
    const char* track = "";
    for (size_t i = 0; i < BUSTER_T2_CASE_COUNT; i += 1)
    {
        if (strcmp(g_t2_cases[i].name, name) == 0)
        {
            if (reps == 0u)
            {
                reps = g_t2_cases[i].default_reps;
            }
            track = g_t2_cases[i].track;
            ok = true;
            break;
        }
    }
    if (ok)
    {
        g_t2_rng = UINT64_C(0x9E3779B97F4A7C15);
        double elapsed = 0.0;
        uint64_t digest = UINT64_C(0xcbf29ce484222325);
        if (strcmp(name, "t1_matmul_f32_480") == 0)
        {
            const size_t n = 480u;
            const size_t bytes = n * n * sizeof(float);
            float* const a = (float*)t2_pages(bytes);
            float* const b = (float*)t2_pages(bytes);
            float* const c = (float*)t2_pages(bytes);
            for (size_t i = 0; i < n * n; i += 1)
            {
                a[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 1048576.0f;
                b[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 1048576.0f;
            }
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                if (use_hand)
                {
                    hand_matmul_f32(n, a, b, c, 128u);
                }
                else
                {
                    plain_matmul_f32(n, a, b, c);
                }
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, c, bytes);
            free(a);
            free(b);
            free(c);
        }
        else if (strcmp(name, "t1_matmul_f64_480") == 0)
        {
            const size_t n = 480u;
            const size_t bytes = n * n * sizeof(double);
            double* const a = (double*)t2_pages(bytes);
            double* const b = (double*)t2_pages(bytes);
            double* const c = (double*)t2_pages(bytes);
            for (size_t i = 0; i < n * n; i += 1)
            {
                a[i] = (double)((int64_t)(t2_rng() >> 11) - (INT64_C(1) << 52)) / 4503599627370496.0;
                b[i] = (double)((int64_t)(t2_rng() >> 11) - (INT64_C(1) << 52)) / 4503599627370496.0;
            }
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                if (use_hand)
                {
                    hand_matmul_f64(n, a, b, c, 128u);
                }
                else
                {
                    plain_matmul_f64(n, a, b, c);
                }
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, c, bytes);
            free(a);
            free(b);
            free(c);
        }
        else if (strcmp(name, "t1_matvec_f32_480") == 0)
        {
            const size_t n = 480u;
            float* const a = (float*)t2_pages(n * n * sizeof(float));
            float* const x = (float*)t2_pages(n * sizeof(float));
            float* const y = (float*)t2_pages(n * sizeof(float));
            for (size_t i = 0; i < n * n; i += 1)
            {
                a[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 1048576.0f;
            }
            for (size_t i = 0; i < n; i += 1)
            {
                x[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 1048576.0f;
            }
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                if (use_hand)
                {
                    hand_matvec_f32(n, a, x, y);
                }
                else
                {
                    plain_matvec_f32(n, a, x, y);
                }
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, y, n * sizeof(float));
            free(a);
            free(x);
            free(y);
        }
        else if (strcmp(name, "t1_fir_f32_taps64") == 0)
        {
            const size_t outputs = 4096u;
            const size_t taps = 64u;
            float* const x = (float*)t2_pages((outputs + taps) * sizeof(float));
            float* const h = (float*)t2_pages(taps * sizeof(float));
            float* const y = (float*)t2_pages(outputs * sizeof(float));
            for (size_t i = 0; i < outputs + taps; i += 1)
            {
                x[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 1048576.0f;
            }
            for (size_t i = 0; i < taps; i += 1)
            {
                h[i] = (float)((int32_t)(t2_rng() >> 40) - (1 << 23)) / 8388608.0f;
            }
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                if (use_hand)
                {
                    hand_fir_f32(y, x, h, outputs, taps);
                }
                else
                {
                    plain_fir_f32(y, x, h, outputs, taps);
                }
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, y, outputs * sizeof(float));
            free(x);
            free(h);
            free(y);
        }
        else if (strcmp(name, "t2_compact_u8_50") == 0)
        {
            const size_t n = 65536u;
            uint8_t* const in = (uint8_t*)t2_pages(n);
            uint8_t* const out = (uint8_t*)t2_pages(n + 64u);
            t2_fill_bytes(in, n);
            size_t k = 0u;
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                k = use_hand ? hand_compact_u8(out, in, n, 128u) : plain_compact_u8(out, in, n, 128u);
                g_t2_sink = k;
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, out, k);
            free(in);
            free(out);
        }
        else if (strcmp(name, "t2_compact_u32_50") == 0)
        {
            const size_t n = 65536u;
            uint32_t* const in = (uint32_t*)t2_pages(n * 4u);
            uint32_t* const out = (uint32_t*)t2_pages((n + 64u) * 4u);
            t2_fill_bytes(in, n * 4u);
            size_t k = 0u;
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                k = use_hand ? best_compact_masked(out, in, n, 0x80000000u) : naive_compact(out, in, n, 0x80000000u);
                g_t2_sink = k;
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, out, k * 4u);
            free(in);
            free(out);
        }
        else if (strcmp(name, "t2_compact_u64_50") == 0)
        {
            const size_t n = 65536u;
            uint64_t* const in = (uint64_t*)t2_pages(n * 8u);
            uint64_t* const out = (uint64_t*)t2_pages((n + 8u) * 8u);
            t2_fill_bytes(in, n * 8u);
            size_t k = 0u;
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                k = use_hand ? hand_compact_u64(out, in, n, UINT64_C(0x8000000000000000))
                             : plain_compact_u64(out, in, n, UINT64_C(0x8000000000000000));
                g_t2_sink = k;
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, out, k * 8u);
            free(in);
            free(out);
        }
        else if (strcmp(name, "t3_find_u8_1023") == 0 || strcmp(name, "t3_find_u8_4095") == 0)
        {
            const size_t hit = strcmp(name, "t3_find_u8_1023") == 0 ? 1023u : 4095u;
            uint8_t* const buf = (uint8_t*)t2_pages(16384u);
            memset(buf, 'a', 16384u);
            uint8_t* const p = buf + 21u;
            p[hit] = 'z';
            size_t acc = 0u;
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                acc += use_hand ? best_find(p, 16000u, 'z') : naive_find(p, 16000u, 'z');
            }
            elapsed = t2_now() - t0;
            g_t2_sink = acc;
            digest = t2_fnv(digest, &acc, sizeof(acc));
            free(buf);
        }
        else if (strcmp(name, "t4_lut16_4096") == 0)
        {
            const size_t n = 4096u;
            uint8_t* const in = (uint8_t*)t2_pages(n);
            uint8_t* const out = (uint8_t*)t2_pages(n);
            t2_fill_bytes(in, n);
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                if (use_hand)
                {
                    best_lut16(out, in, n);
                }
                else
                {
                    naive_lut16(out, in, n);
                }
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, out, n);
            free(in);
            free(out);
        }
        else if (strcmp(name, "t4_lut64_4096") == 0 || strcmp(name, "t4_lut256_4096") == 0)
        {
            const bool is256 = strcmp(name, "t4_lut256_4096") == 0;
            const size_t n = 4096u;
            uint8_t* const in = (uint8_t*)t2_pages(n);
            uint8_t* const out = (uint8_t*)t2_pages(n);
            uint8_t tbl[256];
            t2_fill_bytes(in, n);
            t2_fill_bytes(tbl, sizeof(tbl));
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                if (use_hand)
                {
                    if (is256)
                    {
                        hand_lut256(out, in, tbl, n);
                    }
                    else
                    {
                        hand_lut64(out, in, tbl, n);
                    }
                }
                else
                {
                    if (is256)
                    {
                        t4_lut256_ptr_arr(out, in, (const uint8_t (*)[256])tbl, n);
                    }
                    else
                    {
                        t4_lut64_ptr_arr(out, in, (const uint8_t (*)[64])tbl, n);
                    }
                }
            }
            elapsed = t2_now() - t0;
            digest = t2_fnv(digest, out, n);
            free(in);
            free(out);
        }
        else if (strcmp(name, "t5_crc_const_4096") == 0 || strcmp(name, "t5_crc_runtime_4096") == 0)
        {
            const bool is_const = strcmp(name, "t5_crc_const_4096") == 0;
            (void)hand_crc_constants_ok();
            uint32_t tbl[256];
            t2_build_ieee_crc_table(tbl);
            memcpy(g_t5_runtime_crc_tbl, tbl, sizeof(tbl));
            const size_t n = 4096u;
            uint8_t* const in = (uint8_t*)t2_pages(n);
            t2_fill_bytes(in, n);
            uint32_t crc = 1u;
            const double t0 = t2_now();
            for (uint64_t r = 0; r < reps; r += 1)
            {
                if (use_hand)
                {
                    crc = hand_crc(tbl, crc, in, n);
                }
                else if (is_const)
                {
                    crc = t5_crc_const_table(in, n, crc);
                }
                else
                {
                    crc = t5_crc_visible_runtime_obj(crc, in, n);
                }
            }
            elapsed = t2_now() - t0;
            g_t2_sink = crc;
            digest = t2_fnv(digest, &crc, sizeof(crc));
            free(in);
        }
        printf("%s %s %s %llu %.6f %016llx\n",
               name, track, use_hand ? "hand_avx512" : "dut",
               (unsigned long long)reps, elapsed, (unsigned long long)digest);
    }
    return ok;
}

int main(int argc, char** argv)
{
    int result = 1;
    if (argc == 2 && strcmp(argv[1], "list") == 0)
    {
        for (size_t i = 0; i < BUSTER_T2_CASE_COUNT; i += 1)
        {
            printf("%s %s %llu\n", g_t2_cases[i].name, g_t2_cases[i].track, (unsigned long long)g_t2_cases[i].default_reps);
        }
        result = 0;
    }
    else if (argc == 2 && strcmp(argv[1], "check") == 0)
    {
        const bool ok1 = t2_check_t1();
        const bool ok2 = t2_check_t2();
        const bool ok3 = t2_check_t3();
        const bool ok4 = t2_check_t4();
        const bool ok5 = t2_check_t5();
        printf("track2_check T1=%s T2=%s T3=%s T4=%s T5=%s c17_static=%d\n",
               ok1 ? "PASS" : "FAIL", ok2 ? "PASS" : "FAIL", ok3 ? "PASS" : "FAIL",
               ok4 ? "PASS" : "FAIL", ok5 ? "PASS" : "FAIL", (int)BUSTER_T2_HAVE_C17_STATIC);
        result = (ok1 && ok2 && ok3 && ok4 && ok5) ? 0 : 1;
    }
    else if ((argc == 3 || argc == 4) &&
             (strcmp(argv[1], "bench") == 0 || strcmp(argv[1], "bench-hand") == 0))
    {
        const bool use_hand = strcmp(argv[1], "bench-hand") == 0;
        const uint64_t req_reps = argc == 4 ? strtoull(argv[3], NULL, 10) : 0u;
        if (strcmp(argv[2], "all") == 0)
        {
            bool all_ok = true;
            for (size_t i = 0; i < BUSTER_T2_CASE_COUNT; i += 1)
            {
                if (!t2_run_bench_case(g_t2_cases[i].name, req_reps, use_hand))
                {
                    all_ok = false;
                }
            }
            result = all_ok ? 0 : 1;
        }
        else
        {
            result = t2_run_bench_case(argv[2], req_reps, use_hand) ? 0 : 1;
        }
    }
    else
    {
        fprintf(stderr, "usage: track2_harness list | check | bench CASE|all [REPS] | bench-hand CASE|all [REPS]\n");
    }
    return result;
}
