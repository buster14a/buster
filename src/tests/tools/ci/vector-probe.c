// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The optional runner-speed probe's timing contract, with a deterministic clock. These checks do no timing-based
// assertions: they exercise median selection, unchanged fixed work, clock faults and the total deadline. The shell
// draw fixtures cover whether a missing measurement changes qualification or an assignment.
#define _POSIX_C_SOURCE 200809L
#include <time.h>

// Compile this fixture for baseline x86-64, even on a CI glue runner without AVX-512. These synthetic preprocessor
// facts only allow including the production source's target guard; none of them enables compiler target features.
// The tests call its plain integer timing helpers, never its ISA verdict. The shell fixtures build the real probe
// with the production vector flags and check qualification separately. If that predicate gains a feature, this
// fixture must name it too rather than silently bypassing the guard.
#define __AVX512F__ 1
#define __AVX512BW__ 1
#define __AVX512VL__ 1
#define __AVX512DQ__ 1
#define __AVX512CD__ 1
#define __AVX512VBMI__ 1
#define __AVX512VBMI2__ 1
#define __AVX512VPOPCNTDQ__ 1
#define __AVX512BITALG__ 1
#define __AVX512VNNI__ 1
#define __GFNI__ 1
#define __VAES__ 1
#define __AES__ 1
#define __BMI__ 1
#define __BMI2__ 1
#define __LZCNT__ 1
#define __POPCNT__ 1
#define __AVX2__ 1
#define __SSSE3__ 1
#define __SSE4_1__ 1
#define __XSAVE__ 1

static int probe_test_clock_gettime(clockid_t clock, struct timespec* time);
#define clock_gettime probe_test_clock_gettime
#define main probe_feature_main
#include "../../../buster/tools/ci/vector-probe.c"
#undef main
#undef clock_gettime

typedef enum ProbeClockFault ProbeClockFault;
enum ProbeClockFault
{
    PROBE_CLOCK_NONE,
    PROBE_CLOCK_FAILED,
    PROBE_CLOCK_BACKWARDS,
    PROBE_CLOCK_STOPPED,
    PROBE_CLOCK_NEGATIVE_SECONDS,
    PROBE_CLOCK_NEGATIVE_NANOSECONDS,
    PROBE_CLOCK_EXCESS_NANOSECONDS,
    PROBE_CLOCK_OVERFLOW,
};

typedef struct ProbeClockFixture ProbeClockFixture;
struct ProbeClockFixture
{
    uint64_t now;
    uint64_t steps[BUSTER_PROBE_SPEED_SAMPLES];
    uint32_t calls;
    uint32_t fault_call;
    ProbeClockFault fault;
};

static ProbeClockFixture fixture;
static uint32_t checks;
static uint32_t failed;

static int probe_test_clock_gettime(clockid_t clock, struct timespec* time)
{
    const uint64_t before = fixture.now;
    const uint32_t blocks = BUSTER_PROBE_SPEED_ROUNDS / BUSTER_PROBE_SPEED_BLOCK;
    uint32_t sample = fixture.calls > 0 ? (fixture.calls - 1) / blocks : 0;
    sample = sample < BUSTER_PROBE_SPEED_SAMPLES ? sample : BUSTER_PROBE_SPEED_SAMPLES - 1;
    if (fixture.calls > 0)
    {
        fixture.now += fixture.steps[sample];
    }
    fixture.calls += 1;
    time->tv_sec = (time_t)(fixture.now / BUSTER_PROBE_NANOSECONDS);
    time->tv_nsec = (long)(fixture.now % BUSTER_PROBE_NANOSECONDS);
    int status = clock == CLOCK_MONOTONIC ? 0 : -1;
    if (fixture.calls == fixture.fault_call)
    {
        switch (fixture.fault)
        {
            case PROBE_CLOCK_NONE: break;
            case PROBE_CLOCK_FAILED: status = -1; break;
            case PROBE_CLOCK_BACKWARDS:
            {
                time->tv_sec = (time_t)((before - 1) / BUSTER_PROBE_NANOSECONDS);
                time->tv_nsec = (long)((before - 1) % BUSTER_PROBE_NANOSECONDS);
            } break;
            case PROBE_CLOCK_STOPPED:
            {
                time->tv_sec = (time_t)(before / BUSTER_PROBE_NANOSECONDS);
                time->tv_nsec = (long)(before % BUSTER_PROBE_NANOSECONDS);
            } break;
            case PROBE_CLOCK_NEGATIVE_SECONDS: time->tv_sec = -1; break;
            case PROBE_CLOCK_NEGATIVE_NANOSECONDS: time->tv_nsec = -1; break;
            case PROBE_CLOCK_EXCESS_NANOSECONDS: time->tv_nsec = (long)BUSTER_PROBE_NANOSECONDS; break;
            case PROBE_CLOCK_OVERFLOW: time->tv_sec = (time_t)(UINT64_MAX / BUSTER_PROBE_NANOSECONDS + 1); break;
        }
    }
    return status;
}

static void probe_test_reset(void)
{
    fixture = (ProbeClockFixture){
        .now = UINT64_C(5000000000),
        .steps = {
            UINT64_C(250000),
            UINT64_C(2000000),
            UINT64_C(1000000),
        },
    };
}

static void probe_test_expect(bool condition, const char* message)
{
    checks += 1;
    if (!condition)
    {
        failed += 1;
        fprintf(stderr, "vector-probe fixture: %s\n", message);
    }
}

int main(void)
{
    static const uint64_t permutations[][BUSTER_PROBE_SPEED_SAMPLES] = {
        { 1, 2, 3 },
        { 1, 3, 2 },
        { 2, 1, 3 },
        { 2, 3, 1 },
        { 3, 1, 2 },
        { 3, 2, 1 },
        { 2, 2, 3 },
        { 2, 3, 2 },
        { 3, 2, 2 },
        { 2, 2, 2 },
    };
    for (uint32_t i = 0; i < sizeof(permutations) / sizeof(permutations[0]); i += 1)
    {
        ProbeSpeed speed = { 0 };
        memcpy(speed.samples, permutations[i], sizeof(speed.samples));
        probe_test_expect(probe_speed_median(&speed) == 2, "median of every order and equal samples");
    }

    ProbeSpeed speed;
    probe_test_reset();
    const bool measured = probe_speed_measure(&speed);
    probe_test_expect(measured, "a complete measurement succeeds");
    probe_test_expect(fixture.calls == 49, "one start and exactly sixteen blocks per sample");
    probe_test_expect(speed.samples[0] == UINT64_C(4000000) && speed.samples[1] == UINT64_C(32000000) && speed.samples[2] == UINT64_C(16000000), "three elapsed samples keep their original order");
    probe_test_expect(probe_speed_median(&speed) == UINT64_C(16000000), "the reported score is the median, not the fastest sample");
    probe_test_expect(speed.checksum == UINT64_C(5565773470412979294), "every sample completes the same fixed integer work");

    for (uint32_t i = 0; i < 3; i += 1)
    {
        static const uint32_t calls[] = { 1, 10, 18 };
        probe_test_reset();
        fixture.fault = PROBE_CLOCK_FAILED;
        fixture.fault_call = calls[i];
        probe_test_expect(!probe_speed_measure(&speed) && fixture.calls == calls[i], "a clock failure before, during or after a sample refuses the measurement");
    }

    for (ProbeClockFault fault = PROBE_CLOCK_BACKWARDS; fault <= PROBE_CLOCK_OVERFLOW; fault += 1)
    {
        probe_test_reset();
        fixture.fault = fault;
        fixture.fault_call = 5;
        probe_test_expect(!probe_speed_measure(&speed) && fixture.calls == 5, "a nonmonotonic or invalid clock refuses the measurement");
    }

    probe_test_reset();
    fixture.steps[0] = UINT64_C(2000000001);
    probe_test_expect(!probe_speed_measure(&speed) && fixture.calls == 2 && speed.samples[0] == 0, "an interrupted first block cannot become a quick sample");

    probe_test_reset();
    fixture.steps[0] = UINT64_C(40000000);
    fixture.steps[1] = UINT64_C(40000000);
    fixture.steps[2] = UINT64_C(45000000);
    probe_test_expect(probe_speed_measure(&speed) && fixture.calls == 49, "the deadline includes all three samples and accepts its exact boundary");
    probe_test_reset();
    fixture.steps[0] = UINT64_C(40000000);
    fixture.steps[1] = UINT64_C(40000000);
    fixture.steps[2] = UINT64_C(45000001);
    probe_test_expect(!probe_speed_measure(&speed) && fixture.calls == 49 && speed.samples[2] == 0, "partial final work past the total deadline is not a valid third sample");

    printf("vector-probe fixture: %u checks, %u failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
