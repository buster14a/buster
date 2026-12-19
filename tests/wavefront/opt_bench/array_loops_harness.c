// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for the restored core array/numeric loop suite (#5521 M0.1).
// Always compiled by CI clang -O2; array_loops.o is compiled by the compiler under test.
// Usage:
//   harness list
//   harness check
//   harness bench NAME REPS     (REPS == 0 calibrates to ~25 ms; prints: name group elements reps seconds ns_per_elem digest)
//   harness suite REPS          (runs every kernel with fixed reps=0 auto-calibration or given reps)
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "array_loops.h"

enum
{
    BUSTER_AL_BYTES = 8192,
    BUSTER_AL_N_U8 = BUSTER_AL_BYTES,
    BUSTER_AL_N_I16 = BUSTER_AL_BYTES / 2,
    BUSTER_AL_N_I32 = BUSTER_AL_BYTES / 4,
    BUSTER_AL_N_U64 = BUSTER_AL_BYTES / 8,
    BUSTER_AL_N_F64 = BUSTER_AL_BYTES / 8,
    BUSTER_AL_N_AOS = BUSTER_AL_BYTES / 16,
    BUSTER_AL_N_RGB = 2730,
    BUSTER_AL_N_MAT = 32,
};

static uint8_t* g_a8;
static uint8_t* g_b8;
static uint8_t* g_d8;
static uint8_t* g_f8;
static uint8_t* g_rgb8;
static uint8_t* g_g8;
static int16_t* g_a16;
static int16_t* g_b16;
static int32_t* g_a32;
static int32_t* g_b32;
static int32_t* g_d32;
static int32_t* g_p32;
static uint64_t* g_a64;
static uint32_t* g_du32;
static float* g_af;
static float* g_bf;
static float* g_df;
static float* g_yf;
static float* g_ma;
static float* g_mb;
static float* g_mc;
static double* g_ad;
static double* g_bd;
static double* g_yd;
static WfBenchParticle* g_aos;
static uint32_t g_hist[256];
static uint32_t g_crc_table[256];
static volatile uint64_t g_sink;

static uint64_t g_rng_state;

static uint64_t al_rng(void)
{
    uint64_t x = g_rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng_state = x;
    return x * UINT64_C(0x2545F4914F6CDD1D);
}

static void* al_buffer(size_t bytes)
{
    void* const p = aligned_alloc(64u, (bytes + 63u) & ~(size_t)63u);
    if (p == NULL)
    {
        abort();
    }
    return p;
}

static uint64_t al_digest_bytes(uint64_t h, const void* p, size_t bytes)
{
    const uint8_t* const b = (const uint8_t*)p;
    for (size_t i = 0; i < bytes; i += 1)
    {
        h = (h ^ b[i]) * UINT64_C(0x100000001B3);
    }
    return h;
}

static void al_initialize(void)
{
    g_rng_state = UINT64_C(0x9E3779B97F4A7C15);
    for (size_t i = 0; i < BUSTER_AL_N_U8; i += 1)
    {
        g_a8[i] = (uint8_t)al_rng();
        g_b8[i] = (uint8_t)al_rng();
        g_d8[i] = 0u;
        g_f8[i] = (uint8_t)(al_rng() % 200u);
    }
    g_f8[BUSTER_AL_N_U8 - 1] = 250u;
    for (size_t i = 0; i < 3u * BUSTER_AL_N_RGB; i += 1)
    {
        g_rgb8[i] = (uint8_t)al_rng();
    }
    memset(g_g8, 0, BUSTER_AL_N_RGB);
    for (size_t i = 0; i < BUSTER_AL_N_I16; i += 1)
    {
        g_a16[i] = (int16_t)(al_rng() % 2001u) - 1000;
        g_b16[i] = (int16_t)(al_rng() % 2001u) - 1000;
    }
    for (size_t i = 0; i < BUSTER_AL_N_I32; i += 1)
    {
        g_a32[i] = (int32_t)(al_rng() >> 33) - (1 << 30);
        g_b32[i] = (int32_t)(al_rng() >> 33) - (1 << 30);
        g_d32[i] = 0;
        g_p32[i] = (int32_t)(al_rng() & 0xffffu);
        g_af[i] = (float)(al_rng() % 2000u) / 1000.0f - 1.0f;
        g_bf[i] = (float)(al_rng() % 2000u) / 1000.0f - 1.0f;
        g_yf[i] = (float)(al_rng() % 2000u) / 1000.0f - 1.0f;
        g_df[i] = 0.0f;
        g_du32[i] = 0u;
    }
    for (size_t i = 0; i < BUSTER_AL_N_U64; i += 1)
    {
        g_a64[i] = al_rng();
    }
    for (size_t i = 0; i < BUSTER_AL_N_F64; i += 1)
    {
        g_ad[i] = (double)(al_rng() % 2000u) / 1000.0 - 1.0;
        g_bd[i] = (double)(al_rng() % 2000u) / 1000.0 - 1.0;
        g_yd[i] = (double)(al_rng() % 2000u) / 1000.0 - 1.0;
    }
    for (size_t i = 0; i < BUSTER_AL_N_AOS; i += 1)
    {
        g_aos[i].x = (int32_t)(al_rng() >> 40) - (1 << 23);
        g_aos[i].y = (int32_t)al_rng();
        g_aos[i].w = (int32_t)(al_rng() % 1000u);
        g_aos[i].pad = 0;
    }
    for (size_t i = 0; i < BUSTER_AL_N_MAT * BUSTER_AL_N_MAT; i += 1)
    {
        g_ma[i] = (float)(al_rng() % 2000u) / 1000.0f - 1.0f;
        g_mb[i] = (float)(al_rng() % 2000u) / 1000.0f - 1.0f;
        g_mc[i] = 0.0f;
    }
    memset(g_hist, 0, sizeof(g_hist));
    for (uint32_t i = 0; i < 256u; i += 1u)
    {
        uint32_t c = i;
        for (int k = 0; k < 8; k += 1)
        {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
        g_crc_table[i] = c;
    }
}

static uint64_t al_bits_f32(float f)
{
    uint32_t u = 0u;
    memcpy(&u, &f, sizeof(u));
    return (uint64_t)u;
}

static uint64_t al_bits_f64(double d)
{
    uint64_t u = 0u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static uint64_t run_sum_i32(void)
{
    return (uint64_t)k_sum_i32(g_a32, BUSTER_AL_N_I32);
}

static uint64_t run_sum_u8(void)
{
    return (uint64_t)k_sum_u8(g_a8, BUSTER_AL_N_U8);
}

static uint64_t run_dot_i16(void)
{
    return (uint64_t)k_dot_i16(g_a16, g_b16, BUSTER_AL_N_I16);
}

static uint64_t run_max_i32(void)
{
    return (uint64_t)(int64_t)k_max_i32(g_a32, BUSTER_AL_N_I32);
}

static uint64_t run_count_eq_u8(void)
{
    return (uint64_t)k_count_eq_u8(g_a8, BUSTER_AL_N_U8, 77u);
}

static uint64_t run_cond_sum_i32(void)
{
    return (uint64_t)k_cond_sum_i32(g_a32, BUSTER_AL_N_I32, 12345);
}

static uint64_t run_popcount_u64(void)
{
    return k_popcount_u64(g_a64, BUSTER_AL_N_U64);
}

static uint64_t run_aos_sum(void)
{
    return (uint64_t)k_aos_sum(g_aos, BUSTER_AL_N_AOS);
}

static uint64_t run_add_i32(void)
{
    k_add_i32(g_d32, g_a32, g_b32, BUSTER_AL_N_I32);
    return 0u;
}

static uint64_t run_saxpy_f32(void)
{
    k_saxpy_f32(g_yf, g_af, 0.001f, BUSTER_AL_N_I32);
    return 0u;
}

static uint64_t run_scale_u8(void)
{
    k_scale_u8(g_d8, g_a8, 181u, BUSTER_AL_N_U8);
    return 0u;
}

static uint64_t run_blend_u8(void)
{
    k_blend_u8(g_d8, g_a8, g_b8, 77u, BUSTER_AL_N_U8);
    return 0u;
}

static uint64_t run_clamp_i32(void)
{
    k_clamp_i32(g_d32, g_a32, -100000000, 100000000, BUSTER_AL_N_I32);
    return 0u;
}

static uint64_t run_i32_to_f32(void)
{
    k_i32_to_f32(g_df, g_a32, 0.5f, BUSTER_AL_N_I32);
    return 0u;
}

static uint64_t run_fill_u32(void)
{
    k_fill_u32(g_du32, 0xA5A5A5A5u, BUSTER_AL_N_I32);
    return 0u;
}

static uint64_t run_copy_u8(void)
{
    k_copy_u8(g_d8, g_a8, BUSTER_AL_N_U8);
    return 0u;
}

static uint64_t run_stencil3_u8(void)
{
    k_stencil3_u8(g_d8, g_a8, BUSTER_AL_N_U8);
    return 0u;
}

static uint64_t run_rgb_to_gray(void)
{
    k_rgb_to_gray(g_g8, g_rgb8, BUSTER_AL_N_RGB);
    return 0u;
}

static uint64_t run_matmul_f32(void)
{
    memset(g_mc, 0, BUSTER_AL_N_MAT * BUSTER_AL_N_MAT * sizeof(float));
    k_matmul_f32(g_mc, g_ma, g_mb, BUSTER_AL_N_MAT);
    return 0u;
}

static uint64_t run_sum_f64(void)
{
    return al_bits_f64(k_sum_f64(g_ad, BUSTER_AL_N_F64));
}

static uint64_t run_daxpy_f64(void)
{
    k_daxpy_f64(g_yd, g_ad, 0.001, BUSTER_AL_N_F64);
    return 0u;
}

static uint64_t run_dot_f64(void)
{
    return al_bits_f64(k_dot_f64(g_ad, g_bd, BUSTER_AL_N_F64));
}

static uint64_t run_dot_f32(void)
{
    return al_bits_f32(k_dot_f32(g_af, g_bf, BUSTER_AL_N_I32));
}

static uint64_t run_prefix_sum_i32(void)
{
    k_prefix_sum_i32(g_p32, BUSTER_AL_N_I32);
    return 0u;
}

static uint64_t run_histogram_u8(void)
{
    k_histogram_u8(g_hist, g_a8, BUSTER_AL_N_U8);
    return 0u;
}

static uint64_t run_find_u8(void)
{
    return (uint64_t)k_find_u8(g_f8, BUSTER_AL_N_U8, 250u);
}

static uint64_t run_crc32_table(void)
{
    return (uint64_t)k_crc32_table(g_a8, BUSTER_AL_N_U8, g_crc_table);
}

static uint64_t run_fnv1a(void)
{
    return (uint64_t)k_fnv1a(g_a8, BUSTER_AL_N_U8);
}

typedef struct WfAlKernel WfAlKernel;
struct WfAlKernel
{
    const char* name;
    const char* group;
    uint64_t (*run)(void);
    size_t elements;
    uint64_t fixed_reps;
};

static const WfAlKernel g_kernels[] = {
    { "sum_i32", "core19", run_sum_i32, BUSTER_AL_N_I32, 40000u },
    { "sum_u8", "core19", run_sum_u8, BUSTER_AL_N_U8, 20000u },
    { "dot_i16", "core19", run_dot_i16, BUSTER_AL_N_I16, 20000u },
    { "max_i32", "core19", run_max_i32, BUSTER_AL_N_I32, 20000u },
    { "count_eq_u8", "core19", run_count_eq_u8, BUSTER_AL_N_U8, 20000u },
    { "cond_sum_i32", "core19", run_cond_sum_i32, BUSTER_AL_N_I32, 10000u },
    { "popcount_u64", "core19", run_popcount_u64, BUSTER_AL_N_U64, 40000u },
    { "aos_sum", "core19", run_aos_sum, BUSTER_AL_N_AOS, 40000u },
    { "add_i32", "core19", run_add_i32, BUSTER_AL_N_I32, 20000u },
    { "saxpy_f32", "core19", run_saxpy_f32, BUSTER_AL_N_I32, 20000u },
    { "scale_u8", "core19", run_scale_u8, BUSTER_AL_N_U8, 10000u },
    { "blend_u8", "core19", run_blend_u8, BUSTER_AL_N_U8, 10000u },
    { "clamp_i32", "core19", run_clamp_i32, BUSTER_AL_N_I32, 15000u },
    { "i32_to_f32", "core19", run_i32_to_f32, BUSTER_AL_N_I32, 20000u },
    { "fill_u32", "core19", run_fill_u32, BUSTER_AL_N_I32, 40000u },
    { "copy_u8", "core19", run_copy_u8, BUSTER_AL_N_U8, 20000u },
    { "stencil3_u8", "core19", run_stencil3_u8, BUSTER_AL_N_U8 - 2u, 10000u },
    { "rgb_to_gray", "core19", run_rgb_to_gray, BUSTER_AL_N_RGB, 10000u },
    { "matmul_f32", "core19", run_matmul_f32, BUSTER_AL_N_MAT * BUSTER_AL_N_MAT * BUSTER_AL_N_MAT, 1000u },
    { "sum_f64", "core_f64", run_sum_f64, BUSTER_AL_N_F64, 20000u },
    { "daxpy_f64", "core_f64", run_daxpy_f64, BUSTER_AL_N_F64, 20000u },
    { "dot_f64", "core_f64", run_dot_f64, BUSTER_AL_N_F64, 20000u },
    { "dot_f32", "scalar_ctrl", run_dot_f32, BUSTER_AL_N_I32, 15000u },
    { "prefix_sum_i32", "scalar_ctrl", run_prefix_sum_i32, BUSTER_AL_N_I32 - 1u, 15000u },
    { "histogram_u8", "scalar_ctrl", run_histogram_u8, BUSTER_AL_N_U8, 5000u },
    { "find_u8", "scalar_ctrl", run_find_u8, BUSTER_AL_N_U8, 5000u },
    { "crc32_table", "scalar_ctrl", run_crc32_table, BUSTER_AL_N_U8, 2500u },
    { "fnv1a", "scalar_ctrl", run_fnv1a, BUSTER_AL_N_U8, 2500u },
};

#define BUSTER_AL_KERNEL_COUNT (sizeof(g_kernels) / sizeof(g_kernels[0]))

static uint64_t al_digest_all(uint64_t h)
{
    h = al_digest_bytes(h, g_d8, BUSTER_AL_N_U8);
    h = al_digest_bytes(h, g_g8, BUSTER_AL_N_RGB);
    h = al_digest_bytes(h, g_d32, BUSTER_AL_N_I32 * sizeof(int32_t));
    h = al_digest_bytes(h, g_p32, BUSTER_AL_N_I32 * sizeof(int32_t));
    h = al_digest_bytes(h, g_df, BUSTER_AL_N_I32 * sizeof(float));
    h = al_digest_bytes(h, g_yf, BUSTER_AL_N_I32 * sizeof(float));
    h = al_digest_bytes(h, g_yd, BUSTER_AL_N_F64 * sizeof(double));
    h = al_digest_bytes(h, g_du32, BUSTER_AL_N_I32 * sizeof(uint32_t));
    h = al_digest_bytes(h, g_mc, BUSTER_AL_N_MAT * BUSTER_AL_N_MAT * sizeof(float));
    h = al_digest_bytes(h, g_hist, sizeof(g_hist));
    return h;
}

static uint64_t al_compute_digest(const WfAlKernel* k)
{
    al_initialize();
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    for (int r = 0; r < 3; r += 1)
    {
        const uint64_t v = k->run();
        h = al_digest_bytes(h, &v, sizeof(v));
    }
    return al_digest_all(h);
}

static double al_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static double al_time_reps(const WfAlKernel* k, uint64_t reps)
{
    const double start = al_now();
    uint64_t acc = 0u;
    for (uint64_t r = 0; r < reps; r += 1)
    {
        acc ^= k->run();
    }
    g_sink = acc;
    return al_now() - start;
}

static void al_bench_one(const WfAlKernel* k, uint64_t req_reps)
{
    const uint64_t h = al_compute_digest(k);
    al_initialize();
    uint64_t reps = req_reps;
    double seconds = 0.0;
    if (reps == 0u)
    {
        reps = 1u;
        while ((seconds = al_time_reps(k, reps)) < 0.015 && reps < (UINT64_C(1) << 36))
        {
            reps *= 2u;
        }
        reps = (uint64_t)((double)reps * 0.03 / (seconds > 1e-9 ? seconds : 1e-9)) + 1u;
        double best = 1e30;
        for (int s = 0; s < 5; s += 1)
        {
            seconds = al_time_reps(k, reps);
            if (seconds < best)
            {
                best = seconds;
            }
        }
        seconds = best;
    }
    else
    {
        seconds = al_time_reps(k, reps);
    }
    printf("%s %s %zu %llu %.6f %.4f %016llx\n",
           k->name, k->group, k->elements, (unsigned long long)reps,
           seconds, seconds * 1e9 / ((double)reps * (double)k->elements),
           (unsigned long long)h);
}

int main(int argc, char** argv)
{
    int result = 1;
    g_a8 = (uint8_t*)al_buffer(BUSTER_AL_N_U8);
    g_b8 = (uint8_t*)al_buffer(BUSTER_AL_N_U8);
    g_d8 = (uint8_t*)al_buffer(BUSTER_AL_N_U8);
    g_f8 = (uint8_t*)al_buffer(BUSTER_AL_N_U8);
    g_rgb8 = (uint8_t*)al_buffer(3u * BUSTER_AL_N_RGB);
    g_g8 = (uint8_t*)al_buffer(BUSTER_AL_N_RGB);
    g_a16 = (int16_t*)al_buffer(BUSTER_AL_BYTES);
    g_b16 = (int16_t*)al_buffer(BUSTER_AL_BYTES);
    g_a32 = (int32_t*)al_buffer(BUSTER_AL_BYTES);
    g_b32 = (int32_t*)al_buffer(BUSTER_AL_BYTES);
    g_d32 = (int32_t*)al_buffer(BUSTER_AL_BYTES);
    g_p32 = (int32_t*)al_buffer(BUSTER_AL_BYTES);
    g_a64 = (uint64_t*)al_buffer(BUSTER_AL_BYTES);
    g_du32 = (uint32_t*)al_buffer(BUSTER_AL_BYTES);
    g_af = (float*)al_buffer(BUSTER_AL_BYTES);
    g_bf = (float*)al_buffer(BUSTER_AL_BYTES);
    g_df = (float*)al_buffer(BUSTER_AL_BYTES);
    g_yf = (float*)al_buffer(BUSTER_AL_BYTES);
    g_ad = (double*)al_buffer(BUSTER_AL_BYTES);
    g_bd = (double*)al_buffer(BUSTER_AL_BYTES);
    g_yd = (double*)al_buffer(BUSTER_AL_BYTES);
    g_ma = (float*)al_buffer(BUSTER_AL_N_MAT * BUSTER_AL_N_MAT * sizeof(float));
    g_mb = (float*)al_buffer(BUSTER_AL_N_MAT * BUSTER_AL_N_MAT * sizeof(float));
    g_mc = (float*)al_buffer(BUSTER_AL_N_MAT * BUSTER_AL_N_MAT * sizeof(float));
    g_aos = (WfBenchParticle*)al_buffer(BUSTER_AL_N_AOS * sizeof(WfBenchParticle));

    if (argc == 2 && strcmp(argv[1], "list") == 0)
    {
        for (size_t i = 0; i < BUSTER_AL_KERNEL_COUNT; i += 1)
        {
            printf("%s %s %llu\n", g_kernels[i].name, g_kernels[i].group, (unsigned long long)g_kernels[i].fixed_reps);
        }
        result = 0;
    }
    else if (argc == 2 && strcmp(argv[1], "check") == 0)
    {
        for (size_t i = 0; i < BUSTER_AL_KERNEL_COUNT; i += 1)
        {
            const uint64_t h = al_compute_digest(&g_kernels[i]);
            printf("%s %s %016llx\n", g_kernels[i].name, g_kernels[i].group, (unsigned long long)h);
        }
        result = 0;
    }
    else if (argc == 3 && strcmp(argv[1], "fixed") == 0)
    {
        const WfAlKernel* found = NULL;
        for (size_t i = 0; i < BUSTER_AL_KERNEL_COUNT; i += 1)
        {
            if (strcmp(g_kernels[i].name, argv[2]) == 0)
            {
                found = &g_kernels[i];
                break;
            }
        }
        if (found != NULL)
        {
            al_initialize();
            const double seconds = al_time_reps(found, found->fixed_reps);
            printf("%s %s %zu %llu %.6f %.4f\n",
                   found->name, found->group, found->elements, (unsigned long long)found->fixed_reps,
                   seconds, seconds * 1e9 / ((double)found->fixed_reps * (double)found->elements));
            result = 0;
        }
    }
    else if (argc == 4 && strcmp(argv[1], "bench") == 0)
    {
        const uint64_t req_reps = strtoull(argv[3], NULL, 10);
        if (strcmp(argv[2], "all") == 0)
        {
            for (size_t i = 0; i < BUSTER_AL_KERNEL_COUNT; i += 1)
            {
                al_bench_one(&g_kernels[i], req_reps);
            }
            result = 0;
        }
        else
        {
            for (size_t i = 0; i < BUSTER_AL_KERNEL_COUNT; i += 1)
            {
                if (strcmp(g_kernels[i].name, argv[2]) == 0)
                {
                    al_bench_one(&g_kernels[i], req_reps);
                    result = 0;
                    break;
                }
            }
        }
    }
    if (result != 0)
    {
        fprintf(stderr, "usage: array_loops_harness list | check | fixed NAME | bench NAME|all REPS\n");
    }
    return result;
}
