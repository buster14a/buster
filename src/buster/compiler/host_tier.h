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
// The Zen 5 version is selected on features, not on the CPU's model: x86-64-v4, host_isa.h's predicate and the OS's
// AVX-512 state, which Zen 4 and Intel's AVX-512 CPUs from Ice Lake on have too. That version is built with those
// features and tuned for Zen 5, never with -march=znver5, whose SSE4A, AVX-VNNI and MWAITX nothing here asks for (#5827);
// wf_gates' build gate refuses an executable with an instruction outside them. The x86-64-v3 version needs that
// level, AES-NI (interning and stamps hash with AES rounds) and the OS's AVX state. A hypervisor that hides AVX-512's
// state in XCR0 while CPUID still lists the features gets the x86-64-v3 version, as its guests' AVX-512 code traps.
//
// Every function here is BUSTER_HOST_BASELINE: baseline x86-64 on general registers alone whatever the unit's
// -march, with no loop turned into a library call, in a section of its own that wf_gates disassembles to check it.
// They call each other and nothing else: in buster-wf-cc glibc has not started, and the unit's own memcpy and strlen
// are AVX-512. A unit that only tests the selection leaves the entry points unused (BUSTER_MAYBE_UNUSED).
#pragma once

#include <buster/base.h>
#include <cpuid.h>

// BUSTER_HOST_BASELINE_CODE alone leaves a function in its unit's .text: buster-wf-cc's main, a few bytes that the
// engine's own memory functions follow, which would otherwise move within their 64-byte lines.
#define BUSTER_HOST_BASELINE_CODE __attribute__((target("arch=x86-64,general-regs-only"), no_builtin))
#define BUSTER_HOST_BASELINE BUSTER_HOST_BASELINE_CODE __attribute__((section(".text.buster_host_start")))

// CPUID leaf 1, ECX.
#define BUSTER_HOST_LEAF1_SSE3 (UINT32_C(1) << 0)
#define BUSTER_HOST_LEAF1_SSSE3 (UINT32_C(1) << 9)
#define BUSTER_HOST_LEAF1_FMA (UINT32_C(1) << 12)
#define BUSTER_HOST_LEAF1_CX16 (UINT32_C(1) << 13)
#define BUSTER_HOST_LEAF1_SSE4_1 (UINT32_C(1) << 19)
#define BUSTER_HOST_LEAF1_SSE4_2 (UINT32_C(1) << 20)
#define BUSTER_HOST_LEAF1_MOVBE (UINT32_C(1) << 22)
#define BUSTER_HOST_LEAF1_POPCNT (UINT32_C(1) << 23)
#define BUSTER_HOST_LEAF1_AES (UINT32_C(1) << 25)
#define BUSTER_HOST_LEAF1_XSAVE (UINT32_C(1) << 26)
#define BUSTER_HOST_LEAF1_OSXSAVE (UINT32_C(1) << 27)
#define BUSTER_HOST_LEAF1_AVX (UINT32_C(1) << 28)
#define BUSTER_HOST_LEAF1_F16C (UINT32_C(1) << 29)

// CPUID leaf 7, subleaf 0, EBX.
#define BUSTER_HOST_LEAF7_BMI (UINT32_C(1) << 3)
#define BUSTER_HOST_LEAF7_AVX2 (UINT32_C(1) << 5)
#define BUSTER_HOST_LEAF7_BMI2 (UINT32_C(1) << 8)
#define BUSTER_HOST_LEAF7_AVX512F (UINT32_C(1) << 16)
#define BUSTER_HOST_LEAF7_AVX512DQ (UINT32_C(1) << 17)
#define BUSTER_HOST_LEAF7_AVX512CD (UINT32_C(1) << 28)
#define BUSTER_HOST_LEAF7_AVX512BW (UINT32_C(1) << 30)
#define BUSTER_HOST_LEAF7_AVX512VL (UINT32_C(1) << 31)

// CPUID leaf 7, subleaf 0, ECX.
#define BUSTER_HOST_LEAF7_AVX512VBMI (UINT32_C(1) << 1)
#define BUSTER_HOST_LEAF7_AVX512VBMI2 (UINT32_C(1) << 6)
#define BUSTER_HOST_LEAF7_GFNI (UINT32_C(1) << 8)
#define BUSTER_HOST_LEAF7_VAES (UINT32_C(1) << 9)
#define BUSTER_HOST_LEAF7_AVX512VNNI (UINT32_C(1) << 11)
#define BUSTER_HOST_LEAF7_AVX512BITALG (UINT32_C(1) << 12)
#define BUSTER_HOST_LEAF7_AVX512VPOPCNTDQ (UINT32_C(1) << 14)

// CPUID leaf 0x80000001, ECX.
#define BUSTER_HOST_EXTENDED1_LAHF (UINT32_C(1) << 0)
#define BUSTER_HOST_EXTENDED1_LZCNT (UINT32_C(1) << 5)

// XCR0: the state the OS saves and restores. SSE and AVX (bits 1 and 2); AVX-512's opmask registers, the upper
// halves of ZMM0 to ZMM15, and ZMM16 to ZMM31 (bits 5, 6 and 7).
#define BUSTER_HOST_XCR0_AVX UINT64_C(0x06)
#define BUSTER_HOST_XCR0_AVX512 UINT64_C(0xe6)

// x86-64-v3 (its own features and x86-64-v2's) and AES-NI.
#define BUSTER_HOST_V3_LEAF1                                                                                                                             \
    (BUSTER_HOST_LEAF1_SSE3 | BUSTER_HOST_LEAF1_SSSE3 | BUSTER_HOST_LEAF1_FMA | BUSTER_HOST_LEAF1_CX16 | BUSTER_HOST_LEAF1_SSE4_1 | BUSTER_HOST_LEAF1_SSE4_2 | \
     BUSTER_HOST_LEAF1_MOVBE | BUSTER_HOST_LEAF1_POPCNT | BUSTER_HOST_LEAF1_AES | BUSTER_HOST_LEAF1_XSAVE | BUSTER_HOST_LEAF1_OSXSAVE | BUSTER_HOST_LEAF1_AVX |  \
     BUSTER_HOST_LEAF1_F16C)
#define BUSTER_HOST_V3_LEAF7_EBX (BUSTER_HOST_LEAF7_BMI | BUSTER_HOST_LEAF7_AVX2 | BUSTER_HOST_LEAF7_BMI2)
#define BUSTER_HOST_V3_EXTENDED1 (BUSTER_HOST_EXTENDED1_LAHF | BUSTER_HOST_EXTENDED1_LZCNT)

// The Zen 5 version beyond x86-64-v3: x86-64-v4's features and host_isa.h's predicate's.
#define BUSTER_HOST_ZEN5_LEAF7_EBX (BUSTER_HOST_LEAF7_AVX512F | BUSTER_HOST_LEAF7_AVX512DQ | BUSTER_HOST_LEAF7_AVX512CD | BUSTER_HOST_LEAF7_AVX512BW | BUSTER_HOST_LEAF7_AVX512VL)
#define BUSTER_HOST_ZEN5_LEAF7_ECX                                                                                                                  \
    (BUSTER_HOST_LEAF7_AVX512VBMI | BUSTER_HOST_LEAF7_AVX512VBMI2 | BUSTER_HOST_LEAF7_GFNI | BUSTER_HOST_LEAF7_VAES | BUSTER_HOST_LEAF7_AVX512VNNI | \
     BUSTER_HOST_LEAF7_AVX512BITALG | BUSTER_HOST_LEAF7_AVX512VPOPCNTDQ)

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

BUSTER_HOST_BASELINE static HostTier host_tier_select(const HostCpu* cpu)
{
    const bool v3 = (cpu->leaf1_ecx & BUSTER_HOST_V3_LEAF1) == BUSTER_HOST_V3_LEAF1 && (cpu->leaf7_ebx & BUSTER_HOST_V3_LEAF7_EBX) == BUSTER_HOST_V3_LEAF7_EBX &&
                    (cpu->extended1_ecx & BUSTER_HOST_V3_EXTENDED1) == BUSTER_HOST_V3_EXTENDED1 && (cpu->xcr0 & BUSTER_HOST_XCR0_AVX) == BUSTER_HOST_XCR0_AVX;
    const bool zen5 = v3 && (cpu->leaf7_ebx & BUSTER_HOST_ZEN5_LEAF7_EBX) == BUSTER_HOST_ZEN5_LEAF7_EBX &&
                      (cpu->leaf7_ecx & BUSTER_HOST_ZEN5_LEAF7_ECX) == BUSTER_HOST_ZEN5_LEAF7_ECX && (cpu->xcr0 & BUSTER_HOST_XCR0_AVX512) == BUSTER_HOST_XCR0_AVX512;
    return zen5 ? HOST_TIER_ZEN5 : v3 ? HOST_TIER_V3 : HOST_TIER_NONE;
}

// Three CPUID leaves and one XGETBV per process. CPUID exits to the hypervisor in a virtual machine, so none is
// asked that the selection can do without.
BUSTER_HOST_BASELINE static HostCpu host_cpu_read(void)
{
    // At -O0 an aggregate zero initializer calls memset before glibc resolves its IFUNC.
    HostCpu cpu;
    cpu.leaf7_ebx = 0;
    cpu.leaf7_ecx = 0;
    cpu.xcr0 = 0;
    uint32_t eax = 0;
    uint32_t ebx = 0;
    uint32_t ecx = 0;
    uint32_t edx = 0;
    __cpuid(1, eax, ebx, ecx, edx);
    cpu.leaf1_ecx = ecx;
    // A CPU with AVX has leaf 0xd, and so leaf 7. One without runs neither version, and may have no leaf 7 to ask.
    if ((cpu.leaf1_ecx & BUSTER_HOST_LEAF1_AVX) != 0)
    {
        __cpuid_count(7, 0, eax, ebx, ecx, edx);
        cpu.leaf7_ebx = ebx;
        cpu.leaf7_ecx = ecx;
    }
    // Every x86-64 CPU has leaf 0x80000001: long mode is one of its bits.
    __cpuid(0x80000001u, eax, ebx, ecx, edx);
    cpu.extended1_ecx = ecx;
    // XGETBV traps unless the OS has enabled XSAVE, which OSXSAVE reports.
    if ((cpu.leaf1_ecx & BUSTER_HOST_LEAF1_OSXSAVE) != 0)
    {
        uint32_t low = 0;
        uint32_t high = 0;
        __asm__("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
        cpu.xcr0 = ((uint64_t)high << 32) | low;
    }
    return cpu;
}

// write(2, ...) by itself: glibc may not have started, and nothing is done about a failure.
BUSTER_HOST_BASELINE static void host_tier_write(const char* text, size_t length)
{
    long result = 1;
    __asm__ volatile("syscall" : "+a"(result) : "D"(2L), "S"(text), "d"(length) : "rcx", "r11", "memory");
    BUSTER_UNUSED(result);
}

// exit_group(code) by itself, for a refusal before glibc has started.
BUSTER_MAYBE_UNUSED BUSTER_HOST_BASELINE __attribute__((noreturn)) static void host_tier_exit(int code)
{
    __asm__ volatile("syscall" : : "a"(231L), "D"((long)code) : "rcx", "r11", "memory");
    __builtin_unreachable();
}

BUSTER_HOST_BASELINE static size_t host_tier_length(const char* text)
{
    size_t length = 0;
    while (text[length] != 0)
    {
        length += 1;
    }
    return length;
}

// "TOOL: error: MESSAGE" and a newline.
BUSTER_HOST_BASELINE static void host_tier_error(const char* tool, const char* message)
{
    host_tier_write(tool, host_tier_length(tool));
    host_tier_write(": error: ", 9);
    host_tier_write(message, host_tier_length(message));
    host_tier_write("\n", 1);
}

// Whether `text` starts with `prefix`; *rest is then what follows it.
BUSTER_HOST_BASELINE static bool host_tier_prefix(const char* text, const char* prefix, const char** rest)
{
    size_t at = 0;
    while (prefix[at] != 0 && text[at] == prefix[at])
    {
        at += 1;
    }
    const bool matched = prefix[at] == 0;
    if (matched)
    {
        *rest = text + at;
    }
    return matched;
}

// The version to run: HOST_TIER_NONE once it has written why none does. A first argument --host-tier=zen5 or
// --host-tier=v3 forces that version, for tests and for measuring the x86-64-v3 version on an AVX-512 host; it is
// refused on a CPU that doesn't run the version. *forced tells the caller to drop that argument.
BUSTER_MAYBE_UNUSED BUSTER_HOST_BASELINE static HostTier host_tier_start(const char* tool, int argc, char** argv, bool* forced)
{
    const HostCpu cpu = host_cpu_read();
    const HostTier runs = host_tier_select(&cpu);
    HostTier tier = runs;
    const char* name = "";
    *forced = argc >= 2 && host_tier_prefix(argv[1], "--host-tier=", &name);
    if (*forced)
    {
        const char* rest = "";
        const bool zen5 = host_tier_prefix(name, "zen5", &rest) && rest[0] == 0;
        const bool v3 = !zen5 && host_tier_prefix(name, "v3", &rest) && rest[0] == 0;
        tier = zen5 ? HOST_TIER_ZEN5 : v3 ? HOST_TIER_V3 : HOST_TIER_NONE;
        if (tier == HOST_TIER_NONE)
        {
            host_tier_error(tool, "--host-tier takes zen5 or v3");
        }
        else if (tier == HOST_TIER_ZEN5 && runs != HOST_TIER_ZEN5)
        {
            host_tier_error(tool, "--host-tier=zen5 needs AVX-512 F, BW, VL, DQ, CD, VBMI, VBMI2, VPOPCNTDQ, BITALG and VNNI, GFNI, VAES and the OS's AVX-512 state, "
                                  "which this CPU or its OS lacks");
            tier = HOST_TIER_NONE;
        }
        else if (runs == HOST_TIER_NONE)
        {
            host_tier_error(tool, "--host-tier=v3 needs an x86-64-v3 CPU with AES-NI and an OS that enables AVX, which this CPU or its OS lacks");
            tier = HOST_TIER_NONE;
        }
    }
    else if (runs == HOST_TIER_NONE)
    {
        host_tier_error(tool, "buster needs an x86-64-v3 CPU with AES-NI (AVX2, BMI2, FMA, LZCNT, MOVBE) and an OS that enables AVX, which this CPU or its OS lacks");
    }
    return tier;
}

// A build with the Zen 5 version alone, asked for the x86-64-v3 version by the CPU or by --host-tier=v3.
BUSTER_MAYBE_UNUSED BUSTER_HOST_BASELINE static void host_tier_unbuilt(const char* tool)
{
    host_tier_error(tool, "this build has no x86-64-v3 version yet (buster14a/buster#5672): it needs AVX-512 F, BW, VL, DQ, CD, VBMI, VBMI2, VPOPCNTDQ, BITALG and VNNI, "
                          "GFNI, VAES and the OS's AVX-512 state");
}

// A build with the x86-64-v3 version alone, asked for the Zen 5 version by --host-tier=zen5.
BUSTER_MAYBE_UNUSED BUSTER_HOST_BASELINE static void host_tier_unbuilt_zen5(const char* tool)
{
    host_tier_error(tool, "this build has no Zen 5 version (built for x86-64-v3 with AES-NI alone; buster14a/buster#5672)");
}
