// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The backends' benchmarks' clock and counters (#136, #5003): a monotonic clock, user-space cycles, instructions and the
// throttle event from perf_event_open, and the median of a benchmark's passes. Tier 0's measurement
// (tier0_benchmark_measure.c), the IR's (ir_source_benchmark.c, ir_source_passes.c) and Tier 1's
// (tier1_select_source_benchmark.c, tier1_code_certificate_benchmark.c) share them. They were
// tier0_benchmark_measure.c's, and stay where Tier 0 goes (#3817).

#ifndef BUSTER_BENCHMARK_MEASURE_INCLUDED
#define BUSTER_BENCHMARK_MEASURE_INCLUDED

// OS-dependent includes
#include <time.h>
#include <unistd.h>
#include <linux/perf_event.h>
#include <sys/syscall.h>

// A benchmark's passes, whose median it reports; the most functions a corpus holds; and Zen 5's throttle event.
#define BUSTER_TIER0_BENCHMARK_PASSES 21
#define BUSTER_TIER0_BENCHMARK_MAX_FUNCTIONS (1u << 20)
#define BUSTER_TIER0_BENCHMARK_THROTTLE_EVENT 0x1000008a0ull

static uint64_t tier0_benchmark_now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC_RAW, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

typedef struct Tier0BenchmarkCounters Tier0BenchmarkCounters;
struct Tier0BenchmarkCounters
{
    int cycles;
    int instructions;
    int throttle;
};

static int tier0_benchmark_counter(uint32_t type, uint64_t config)
{
    struct perf_event_attr attributes;
    memset(&attributes, 0, sizeof(attributes));
    attributes.size = sizeof(attributes);
    attributes.type = type;
    attributes.config = config;
    attributes.exclude_kernel = 1;
    attributes.exclude_hv = 1;
    return (int)syscall(SYS_perf_event_open, &attributes, 0, -1, -1, PERF_FLAG_FD_CLOEXEC);
}

static uint64_t tier0_benchmark_count(int counter)
{
    uint64_t result = 0;
    if (counter < 0 || read(counter, &result, sizeof(result)) != (ssize_t)sizeof(result))
    {
        result = 0;
    }
    return result;
}

typedef struct Tier0BenchmarkReading Tier0BenchmarkReading;
struct Tier0BenchmarkReading
{
    uint64_t nanoseconds;
    uint64_t cycles;
    uint64_t instructions;
    uint64_t throttle;
    // A run's functions whose compile, sizing or encoding failed (tier0_benchmark_run): a run with any measured less.
    uint32_t failures;
};

static Tier0BenchmarkReading tier0_benchmark_read(Tier0BenchmarkCounters counters)
{
    Tier0BenchmarkReading reading;
    reading.cycles = tier0_benchmark_count(counters.cycles);
    reading.instructions = tier0_benchmark_count(counters.instructions);
    reading.throttle = tier0_benchmark_count(counters.throttle);
    reading.nanoseconds = tier0_benchmark_now();
    return reading;
}

static double tier0_benchmark_median(const double* values)
{
    double result = 0;
    for (uint32_t i = 0; i < BUSTER_TIER0_BENCHMARK_PASSES; i += 1)
    {
        uint32_t less = 0;
        uint32_t equal = 0;
        for (uint32_t j = 0; j < BUSTER_TIER0_BENCHMARK_PASSES; j += 1)
        {
            less += values[j] < values[i] ? 1 : 0;
            equal += values[j] == values[i] ? 1 : 0;
        }
        if (less <= BUSTER_TIER0_BENCHMARK_PASSES / 2 && less + equal > BUSTER_TIER0_BENCHMARK_PASSES / 2)
        {
            result = values[i];
        }
    }
    return result;
}

#endif
