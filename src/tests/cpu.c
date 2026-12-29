// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of `cpu` (#5672): the selection, over CPUID and XCR0 values frozen from two machines, where each feature that a version needs is cleared in
// turn, which must take the version away, as must the OS state it needs. Then this CPU's own values, against the compiler runtime's CPU model, and what
// the start says and picks.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <buster/cpu.h>
#include <tests/test.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct CpuTestMachine CpuTestMachine;
struct CpuTestMachine
{
    const char* name;
    HostCpu cpu;
};

static const CpuTestMachine cpu_test_machines[] = {
    // host_cpu_read on benchpress (Ryzen 7 9700X, Linux 6.18.50), 2026-12-21.
    {
        .name = "Ryzen 7 9700X",
        .cpu = {
            .leaf1_ecx = 0x7ed8320bu,
            .leaf7_ebx = 0xf1bf97abu,
            .leaf7_ecx = 0x19405fdeu,
            .extended1_ecx = 0x75c237ffu,
            .xcr0 = 0x2e7u,
        },
    },
    // host_cpu_read in a cloud session's container (Intel Xeon, family 6 model 167, under a hypervisor), 2026-12-21.
    {
        .name = "Intel Xeon (cloud)",
        .cpu = {
            .leaf1_ecx = 0xfffa3203u,
            .leaf7_ebx = 0xf1bf2ffbu,
            .leaf7_ecx = 0x1b415f5eu,
            .extended1_ecx = 0x00000121u,
            .xcr0 = 0x602e7u,
        },
    },
};

// The version left once a bit is gone, from the bits each version needs, written here apart from cpu.c's.
BUSTER_TEST(cpu_features)
{
    // x86-64-v3 and AES-NI. Leaf 1 ECX: SSE3 (bit 0), SSSE3 (9), FMA (12), CMPXCHG16B (13), SSE4.1 (19), SSE4.2 (20),
    // MOVBE (22), POPCNT (23), AES (25), XSAVE (26), OSXSAVE (27), AVX (28), F16C (29). Leaf 7 EBX: BMI1 (3), AVX2 (5),
    // BMI2 (8). Leaf 0x80000001 ECX: LAHF (0), LZCNT (5).
    const uint32_t needs_v3_leaf1 = 0x3ed83201u;
    const uint32_t needs_v3_leaf7_ebx = 0x00000128u;
    const uint32_t needs_v3_extended1 = 0x00000021u;
    // The Zen 5 version beyond them. Leaf 7 EBX: AVX-512 F (16), DQ (17), CD (28), BW (30), VL (31). Leaf 7 ECX: VBMI
    // (1), VBMI2 (6), GFNI (8), VAES (9), VNNI (11), BITALG (12), VPOPCNTDQ (14).
    const uint32_t needs_zen5_leaf7_ebx = 0xd0030000u;
    const uint32_t needs_zen5_leaf7_ecx = 0x00005b42u;
    for (uint32_t m = 0u; m < BUSTER_ARRAY_LENGTH(cpu_test_machines); m += 1u)
    {
        const HostCpu real = cpu_test_machines[m].cpu;
        BUSTER_CHECK(host_tier_select(&real) == HOST_TIER_ZEN5);
        for (uint32_t bit = 0u; bit < 32u; bit += 1u)
        {
            const uint32_t mask = UINT32_C(1) << bit;
            // [0] leaf 1, [1] leaf 7 EBX, [2] leaf 7 ECX, [3] leaf 0x80000001.
            const HostTier without[4] = {
                (needs_v3_leaf1 & mask) != 0u ? HOST_TIER_NONE : HOST_TIER_ZEN5,
                (needs_v3_leaf7_ebx & mask) != 0u ? HOST_TIER_NONE : (needs_zen5_leaf7_ebx & mask) != 0u ? HOST_TIER_V3 : HOST_TIER_ZEN5,
                (needs_zen5_leaf7_ecx & mask) != 0u ? HOST_TIER_V3 : HOST_TIER_ZEN5,
                (needs_v3_extended1 & mask) != 0u ? HOST_TIER_NONE : HOST_TIER_ZEN5,
            };
            for (uint32_t field = 0u; field < 4u; field += 1u)
            {
                HostCpu cpu = real;
                uint32_t* const words[4] = { &cpu.leaf1_ecx, &cpu.leaf7_ebx, &cpu.leaf7_ecx, &cpu.extended1_ecx };
                *words[field] &= ~mask;
                if (!BUSTER_CHECK(host_tier_select(&cpu) == without[field]))
                {
                    fprintf(stderr, "  %s: field %u without bit %u selects %d, not %d\n", cpu_test_machines[m].name, field, bit, (int)host_tier_select(&cpu), (int)without[field]);
                }
            }
        }
        // XCR0: without the opmask, the ZMM upper halves or ZMM16 to ZMM31 (bits 5, 6, 7) a hypervisor or OS has hidden
        // AVX-512 and the x86-64-v3 version runs; without AVX's or SSE's state (bits 2, 1) nothing does.
        for (uint32_t bit = 1u; bit < 8u; bit += 1u)
        {
            HostCpu cpu = real;
            cpu.xcr0 &= ~(UINT64_C(1) << bit);
            const HostTier expected = bit == 1u || bit == 2u ? HOST_TIER_NONE : bit >= 5u ? HOST_TIER_V3 : HOST_TIER_ZEN5;
            if (!BUSTER_CHECK(host_tier_select(&cpu) == expected))
            {
                fprintf(stderr, "  %s: XCR0 without bit %u selects %d, not %d\n", cpu_test_machines[m].name, bit, (int)host_tier_select(&cpu), (int)expected);
            }
        }
    }
    // A CPU with no AVX-512 at all and XCR0 = 7, as Zen 3 and Intel's client CPUs since Alder Lake report; one with
    // nothing; one with everything.
    HostCpu plain = cpu_test_machines[0].cpu;
    plain.leaf7_ebx &= ~needs_zen5_leaf7_ebx;
    plain.leaf7_ecx &= ~needs_zen5_leaf7_ecx;
    plain.xcr0 = 0x7u;
    const HostCpu nothing = { 0 };
    const HostCpu everything = {
        .leaf1_ecx = UINT32_MAX,
        .leaf7_ebx = UINT32_MAX,
        .leaf7_ecx = UINT32_MAX,
        .extended1_ecx = UINT32_MAX,
        .xcr0 = UINT64_MAX,
    };
    BUSTER_CHECK(host_tier_select(&plain) == HOST_TIER_V3);
    BUSTER_CHECK(host_tier_select(&nothing) == HOST_TIER_NONE);
    BUSTER_CHECK(host_tier_select(&everything) == HOST_TIER_ZEN5);
}

// The compiler runtime's CPU model, which reads the OS's state too.
static HostTier cpu_test_oracle(void)
{
    const bool oracle_v3 = __builtin_cpu_supports("x86-64-v3") != 0 && __builtin_cpu_supports("aes") != 0;
    const bool oracle_zen5 = oracle_v3 && __builtin_cpu_supports("x86-64-v4") != 0 && __builtin_cpu_supports("avx512vbmi") != 0 && __builtin_cpu_supports("avx512vbmi2") != 0 &&
                             __builtin_cpu_supports("avx512vpopcntdq") != 0 && __builtin_cpu_supports("avx512bitalg") != 0 && __builtin_cpu_supports("avx512vnni") != 0 &&
                             __builtin_cpu_supports("gfni") != 0 && __builtin_cpu_supports("vaes") != 0;
    return oracle_zen5 ? HOST_TIER_ZEN5 : oracle_v3 ? HOST_TIER_V3 : HOST_TIER_NONE;
}

BUSTER_TEST(cpu_this_one)
{
    const HostCpu here = host_cpu_read();
    if (!BUSTER_CHECK(host_tier_select(&here) == cpu_test_oracle()))
    {
        fprintf(stderr, "  this CPU selects %d, the compiler runtime's CPU model %d (leaf 1 %08x, leaf 7 %08x %08x, extended %08x, XCR0 %llx)\n", (int)host_tier_select(&here),
                (int)cpu_test_oracle(), here.leaf1_ecx, here.leaf7_ebx, here.leaf7_ecx, here.extended1_ecx, (unsigned long long)here.xcr0);
    }
}

// What the start says, which it writes past the C library: a process that starts with one argument, or none, and then leaves by host_tier_exit with
// 40 and the version. Returns the exit status.
static int cpu_test_start(const char* argument, char* said, size_t room, bool* forced)
{
    int ends[2] = { -1, -1 };
    int status = -1;
    if (BUSTER_CHECK(pipe(ends) == 0))
    {
        const pid_t child = fork();
        if (child == 0)
        {
            char name[] = "test";
            char* const arguments[] = { name, (char*)(uintptr_t)argument, NULL };
            bool given = false;
            dup2(ends[1], STDERR_FILENO);
            const HostTier tier = host_tier_start("tool", argument != NULL ? 2 : 1, (char**)(uintptr_t)arguments, &given);
            host_tier_exit(40 + (int)tier + (given ? 10 : 0));
        }
        close(ends[1]);
        size_t length = 0;
        ssize_t more = 1;
        while (more > 0 && length + 1 < room)
        {
            more = read(ends[0], said + length, room - 1 - length);
            length += more > 0 ? (size_t)more : 0;
        }
        said[length] = 0;
        close(ends[0]);
        BUSTER_CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status));
        status = WEXITSTATUS(status) - 40;
        *forced = status >= 10;
        status -= *forced ? 10 : 0;
    }
    return status;
}

BUSTER_TEST(cpu_start)
{
    const HostTier runs = cpu_test_oracle();
    char said[1024];
    bool forced = false;
    // By itself it picks what this CPU runs, and says why where that is nothing.
    BUSTER_CHECK(cpu_test_start(NULL, said, sizeof(said), &forced) == (int)runs && !forced);
    BUSTER_CHECK((runs == HOST_TIER_NONE) == (strncmp(said, "tool: error: buster needs an x86-64-v3 CPU", 42) == 0));
    BUSTER_CHECK((runs == HOST_TIER_NONE) == (said[0] != 0));
    // Another argument is the program's own.
    BUSTER_CHECK(cpu_test_start("--host-tiers=v3", said, sizeof(said), &forced) == (int)runs && !forced);
    // A version that it is told to take, it takes where the CPU runs it, and else refuses by name.
    BUSTER_CHECK(cpu_test_start("--host-tier=zen5", said, sizeof(said), &forced) == (runs == HOST_TIER_ZEN5 ? (int)HOST_TIER_ZEN5 : (int)HOST_TIER_NONE) && forced);
    BUSTER_CHECK((runs != HOST_TIER_ZEN5) == (strncmp(said, "tool: error: --host-tier=zen5 needs AVX-512", 43) == 0));
    BUSTER_CHECK(cpu_test_start("--host-tier=v3", said, sizeof(said), &forced) == (runs != HOST_TIER_NONE ? (int)HOST_TIER_V3 : (int)HOST_TIER_NONE) && forced);
    BUSTER_CHECK((runs == HOST_TIER_NONE) == (strncmp(said, "tool: error: --host-tier=v3 needs", 33) == 0));
    static const char* const others[] = { "--host-tier=", "--host-tier=v4", "--host-tier=zen", "--host-tier=zen55", "--host-tier=v3 " };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(others); i += 1)
    {
        BUSTER_CHECK(cpu_test_start(others[i], said, sizeof(said), &forced) == (int)HOST_TIER_NONE && forced);
        BUSTER_CHECK(strcmp(said, "tool: error: --host-tier takes zen5 or v3\n") == 0);
    }
}
