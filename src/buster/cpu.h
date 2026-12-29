// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Host execution only: which version of the engine this CPU and its OS run (#5672), decided once when a shipped
// executable starts and before any of its code that needs more than baseline x86-64. Not what a generated program
// may use.
//
//   host_cpu_read       CPUID leaves 1, 7 and 0x80000001 and XCR0, as this CPU and its OS give them
//   host_tier_select    the version those values run: the Zen 5 version, the x86-64-v3 version, or neither
//   host_tier_start     both, with a first argument --host-tier=NAME forcing a version; writes why it refuses
//   host_tier_unbuilt        the refusal of a build that holds no x86-64-v3 version
//   host_tier_unbuilt_zen5   the refusal of a build that holds no Zen 5 version
//   host_tier_exit           exit_group, for a refusal before glibc has started
//
// The Zen 5 version is selected on features, not on the CPU's model: x86-64-v4, isa.h's predicate and the OS's
// AVX-512 state, which Zen 4 and Intel's AVX-512 CPUs from Ice Lake on have too. That version is built with those
// features and tuned for Zen 5, never with -march=znver5, whose SSE4A, AVX-VNNI and MWAITX nothing here asks for (#5827);
// wf_gates' build gate refuses an executable with an instruction outside them. The x86-64-v3 version needs that
// level, AES-NI (interning and stamps hash with AES rounds) and the OS's AVX state. A hypervisor that hides AVX-512's
// state in XCR0 while CPUID still lists the features gets the x86-64-v3 version, as its guests' AVX-512 code traps.
//
// Every function here is BUSTER_HOST_BASELINE: baseline x86-64 on general registers alone whatever the unit's
// -march, with no loop turned into a library call, in a section of its own that wf_gates disassembles to check it.
// They call each other and nothing else: in buster-cc glibc has not started, and the unit's own memcpy and strlen
// are AVX-512.
#pragma once

#include "base.h"
#include <stdbool.h>
#include <stdint.h>

// The same for a declaration, on which clang refuses no_builtin. `unused`, because in a program that is one file each function is internal, and none
// uses them all.
#define BUSTER_HOST_BASELINE_DECLARED __attribute__((target("arch=x86-64,general-regs-only"), section(".text.buster_host_start"), unused))

// BUSTER_HOST_BASELINE_CODE alone leaves a function in its unit's .text: buster-cc's main, a few bytes that the
// engine's own memory functions follow, which would otherwise move within their 64-byte lines.
#define BUSTER_HOST_BASELINE_CODE __attribute__((target("arch=x86-64,general-regs-only"), no_builtin))
#define BUSTER_HOST_BASELINE BUSTER_HOST_BASELINE_CODE __attribute__((section(".text.buster_host_start")))

typedef enum HostTier
{
    HOST_TIER_NONE = 0,
    HOST_TIER_V3 = 1,
    HOST_TIER_ZEN5 = 2,
} HostTier;

// What the selection reads, as CPUID and XGETBV return it. A field the CPU has no leaf for, or the OS no XGETBV
// for, is 0.
typedef struct HostCpu HostCpu;
struct HostCpu
{
    uint32_t leaf1_ecx;
    uint32_t leaf7_ebx;
    uint32_t leaf7_ecx;
    uint32_t extended1_ecx;
    uint64_t xcr0;
};

BUSTER_HOST_BASELINE_DECLARED HostTier host_tier_select(const HostCpu* cpu);

BUSTER_HOST_BASELINE_DECLARED HostCpu host_cpu_read(void);

BUSTER_HOST_BASELINE_DECLARED __attribute__((noreturn)) void host_tier_exit(int code);

BUSTER_HOST_BASELINE_DECLARED HostTier host_tier_start(const char* tool, int argc, char** argv, bool* forced);

BUSTER_HOST_BASELINE_DECLARED void host_tier_unbuilt(const char* tool);

BUSTER_HOST_BASELINE_DECLARED void host_tier_unbuilt_zen5(const char* tool);
