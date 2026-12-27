// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The vector draws' probe (#2033, #2924; docs/ci.md, "The vector row"): whether this CPU and its OS enable everything
// the explicit vector target uses. src/buster/tools/ci/vector-draw.c's `probe` builds it with that target's feature
// flags
// (cmake/BusterSettings.cmake's but -mtune=znver5, which GCC before 14 doesn't know, by the image's cc: the hosted toolchain isn't installed yet) and runs it before a
// candidate does anything else. It asks for x86-64-v4's level and every feature isa.h's predicate names;
// __builtin_cpu_supports reads what the OS enables too, so a VM that masks AVX-512 fails it, whatever its model. Its #if
// is the predicate itself, so flags that don't select the vector path don't compile it. src/buster/tools/ci/changes.c's
// self-test
// keeps the predicate, these lists and the build's flags in step. Prints a `FEATURE<TAB>yes|no` line each; exits 0 when
// every one is enabled. With --speed, a qualified CPU also times three fixed amounts of integer work (#2658). This
// is a short check for a badly degraded hosted runner, not a compiler benchmark. The collector keeps its existing
// CPU-model order for ordinary runners. The no-argument feature check, which product installation repeats, does no
// timed work. A timing failure exits 2 and publishes no speed_ns: it must not change the separate ISA verdict.
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#if !(defined(__AVX512F__) && defined(__AVX512BW__) && defined(__AVX512VL__) && defined(__AVX512DQ__) && defined(__AVX512CD__) && \
    defined(__AVX512VBMI__) && defined(__AVX512VBMI2__) && defined(__AVX512VPOPCNTDQ__) && defined(__AVX512BITALG__) && \
    defined(__AVX512VNNI__) && defined(__GFNI__) && defined(__VAES__) && defined(__AES__) && defined(__BMI__) && \
    defined(__BMI2__) && defined(__LZCNT__) && defined(__POPCNT__) && defined(__AVX2__) && defined(__SSSE3__) && \
    defined(__SSE4_1__) && defined(__XSAVE__))
#error "the vector target's flags don't select isa.h's vector path"
#endif

#define BUSTER_PROBE_SPEED_SAMPLES 3
#define BUSTER_PROBE_SPEED_ROUNDS UINT32_C(16777216)
#define BUSTER_PROBE_SPEED_BLOCK UINT32_C(1048576)
#define BUSTER_PROBE_SPEED_LIMIT_NS UINT64_C(2000000000)
#define BUSTER_PROBE_NANOSECONDS UINT64_C(1000000000)

typedef struct ProbeSpeed ProbeSpeed;
struct ProbeSpeed
{
    uint64_t samples[BUSTER_PROBE_SPEED_SAMPLES];
    uint64_t checksum;
};

// A monotonic timestamp represented without signed overflow. A failed or invalid clock has no ranking value.
static bool probe_clock_ns(uint64_t* nanoseconds)
{
    struct timespec time;
    bool valid = clock_gettime(CLOCK_MONOTONIC, &time) == 0;
    if (valid)
    {
        valid = time.tv_sec >= 0 && time.tv_nsec >= 0 && (uint64_t)time.tv_nsec < BUSTER_PROBE_NANOSECONDS;
        if (valid)
        {
            valid = (uint64_t)time.tv_sec <= (UINT64_MAX - (uint64_t)time.tv_nsec) / BUSTER_PROBE_NANOSECONDS;
        }
        if (valid)
        {
            *nanoseconds = (uint64_t)time.tv_sec * BUSTER_PROBE_NANOSECONDS + (uint64_t)time.tv_nsec;
        }
    }
    return valid;
}

// Deliberately dependent scalar work: the question is whether a serial compiler job gets a CPU, not this model's
// vector arithmetic throughput. The barriers keep every block inside its clock interval and prevent reusing a
// previous sample's identical result. The printed checksum makes the completed work observable too.
static uint64_t probe_speed_work(uint64_t value)
{
    __asm__ volatile("" : "+r"(value) : : "memory");
    for (uint32_t round = 0; round < BUSTER_PROBE_SPEED_BLOCK; round += 1)
    {
        value ^= value >> 23;
        value *= UINT64_C(0x9e3779b185ebca87);
        value ^= value << 17;
    }
    __asm__ volatile("" : "+r"(value) : : "memory");
    return value;
}

// A deadline is checked after each small block, as well as the shell's outer timeout. A pause or clock failure never
// turns partial work into a quick sample. All three samples do exactly the same work, with no adaptive iteration count.
static bool probe_speed_measure(ProbeSpeed* speed)
{
    *speed = (ProbeSpeed){ 0 };
    uint64_t started = 0;
    bool valid = probe_clock_ns(&started);
    uint64_t now = started;
    for (uint32_t sample = 0; valid && sample < BUSTER_PROBE_SPEED_SAMPLES; sample += 1)
    {
        const uint64_t sample_start = now;
        uint64_t value = UINT64_C(0x243f6a8885a308d3);
        for (uint32_t round = 0; valid && round < BUSTER_PROBE_SPEED_ROUNDS; round += BUSTER_PROBE_SPEED_BLOCK)
        {
            value = probe_speed_work(value);
            uint64_t next = 0;
            valid = probe_clock_ns(&next) && next > now && next - started <= BUSTER_PROBE_SPEED_LIMIT_NS;
            if (valid)
            {
                now = next;
            }
        }
        if (valid)
        {
            speed->samples[sample] = now - sample_start;
            speed->checksum = value;
        }
    }
    return valid;
}

static uint64_t probe_speed_median(const ProbeSpeed* speed)
{
    uint64_t first = speed->samples[0];
    uint64_t middle = speed->samples[1];
    const uint64_t last = speed->samples[2];
    if (first > middle)
    {
        const uint64_t swap = first;
        first = middle;
        middle = swap;
    }
    if (middle > last)
    {
        middle = last;
    }
    if (first > middle)
    {
        middle = first;
    }
    return middle;
}

// Prints the feature's line, and returns whether this CPU and its OS enable it.
static int probe_feature(const char* name, int enabled)
{
    printf("%s\t%s\n", name, enabled ? "yes" : "no");
    return enabled != 0;
}

static int probe_qualified(void)
{
    __builtin_cpu_init();
    int qualified = 1;
    qualified &= probe_feature("x86-64-v4", __builtin_cpu_supports("x86-64-v4"));
    qualified &= probe_feature("avx512f", __builtin_cpu_supports("avx512f"));
    qualified &= probe_feature("avx512bw", __builtin_cpu_supports("avx512bw"));
    qualified &= probe_feature("avx512vl", __builtin_cpu_supports("avx512vl"));
    qualified &= probe_feature("avx512dq", __builtin_cpu_supports("avx512dq"));
    qualified &= probe_feature("avx512cd", __builtin_cpu_supports("avx512cd"));
    qualified &= probe_feature("avx512vbmi", __builtin_cpu_supports("avx512vbmi"));
    qualified &= probe_feature("avx512vbmi2", __builtin_cpu_supports("avx512vbmi2"));
    qualified &= probe_feature("avx512vpopcntdq", __builtin_cpu_supports("avx512vpopcntdq"));
    qualified &= probe_feature("avx512bitalg", __builtin_cpu_supports("avx512bitalg"));
    qualified &= probe_feature("avx512vnni", __builtin_cpu_supports("avx512vnni"));
    qualified &= probe_feature("gfni", __builtin_cpu_supports("gfni"));
    qualified &= probe_feature("vaes", __builtin_cpu_supports("vaes"));
    qualified &= probe_feature("aes", __builtin_cpu_supports("aes"));
    qualified &= probe_feature("bmi", __builtin_cpu_supports("bmi"));
    qualified &= probe_feature("bmi2", __builtin_cpu_supports("bmi2"));
    qualified &= probe_feature("lzcnt", __builtin_cpu_supports("lzcnt"));
    qualified &= probe_feature("popcnt", __builtin_cpu_supports("popcnt"));
    qualified &= probe_feature("avx2", __builtin_cpu_supports("avx2"));
    qualified &= probe_feature("ssse3", __builtin_cpu_supports("ssse3"));
    qualified &= probe_feature("sse4.1", __builtin_cpu_supports("sse4.1"));
    qualified &= probe_feature("xsave", __builtin_cpu_supports("xsave"));
    return qualified;
}

int main(int argc, char** argv)
{
    const bool speed_requested = argc == 2 && strcmp(argv[1], "--speed") == 0;
    int status = 2;
    if (argc == 1 || speed_requested)
    {
        const int qualified = probe_qualified();
        status = qualified ? 0 : 1;
        if (qualified && speed_requested)
        {
            ProbeSpeed speed;
            if (probe_speed_measure(&speed))
            {
                for (uint32_t i = 0; i < BUSTER_PROBE_SPEED_SAMPLES; i += 1)
                {
                    printf("speed_sample_%u_ns\t%" PRIu64 "\n", i + 1, speed.samples[i]);
                }
                printf("speed_rounds\t%" PRIu32 "\n", BUSTER_PROBE_SPEED_ROUNDS);
                printf("speed_checksum\t%" PRIu64 "\n", speed.checksum);
                printf("speed_ns\t%" PRIu64 "\n", probe_speed_median(&speed));
            }
            else
            {
                fputs("vector-probe: no speed sample: clock failed, stopped, moved backwards or exceeded the two-second deadline\n", stderr);
                status = 2;
            }
        }
    }
    else
    {
        fputs("usage: vector-probe [--speed]\n", stderr);
    }
    return status;
}
