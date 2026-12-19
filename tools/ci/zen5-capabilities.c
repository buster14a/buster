// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A generic x86-64 admission probe, run before any executable compiled for znver5 (#2035). Build with the trusted
// system cc and -march=x86-64 -mtune=generic; this file must not itself need the target it is deciding whether to run.
// It checks the complete Clang 23.1.4 znver5 instruction set, including AMD extensions absent from the hosted vector
// target, and Linux's AVX-512, protection-key and FSGSBASE enablement. It does not establish benchmark host identity,
// grant privileged instructions, enable shadow stacks, or replace the shared host lock and placement checks.
//
// Instruction-set and CPUID facts were checked against LLVM revision 7a941dfb2877a0b8cf30323fefa85ad019e0b0f5:
// llvm/lib/TargetParser/X86TargetParser.cpp (FeaturesZNVER1 through FeaturesZNVER5 and implied features), and
// llvm/lib/TargetParser/Host.cpp (getHostCPUFeatures). This is an original implementation, not imported LLVM code.
// Update the reviewed requirement set when changing the pinned build compiler. PREFETCHI has two architectural
// advertisements; Zen 5 uses the extended leaf, not the Intel leaf. SSE4.2 and CRC32 share their CPUID bit.
//
// BUSTER_ZEN5_CAPABILITIES_TEST replaces only the hardware readers and entry point at compile time. The production
// executable has no arguments, fixture reader, environment override or success-without-probing mode.

#if !defined(__linux__) || !defined(__x86_64__)
#error "zen5-capabilities needs the Linux x86-64 preparation/measurement host"
#endif
#if defined(__AVX__) || defined(__SSE3__) || defined(__BMI__) || defined(__POPCNT__) || defined(__FSGSBASE__)
#error "compile zen5-capabilities with the generic -march=x86-64 -mtune=generic target"
#endif

#include <buster/base.h>
#include <asm/hwcap2.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/auxv.h>

enum
{
    BUSTER_ZEN5_EAX,
    BUSTER_ZEN5_EBX,
    BUSTER_ZEN5_ECX,
    BUSTER_ZEN5_EDX,
    BUSTER_ZEN5_REGISTER_COUNT,
    BUSTER_ZEN5_REGISTER_BITS = 32
};

enum
{
    BUSTER_ZEN5_LEAF_1,
    BUSTER_ZEN5_LEAF_7_0,
    BUSTER_ZEN5_LEAF_7_1,
    BUSTER_ZEN5_LEAF_D_0,
    BUSTER_ZEN5_LEAF_D_1,
    BUSTER_ZEN5_LEAF_EXT_1,
    BUSTER_ZEN5_LEAF_EXT_8,
    BUSTER_ZEN5_LEAF_EXT_21,
    BUSTER_ZEN5_LEAF_COUNT
};

typedef struct Zen5Query Zen5Query;
struct Zen5Query
{
    uint32_t leaf;
    uint32_t subleaf;
};

static const Zen5Query zen5_queries[BUSTER_ZEN5_LEAF_COUNT] =
{
    {
        .leaf = 1,
        .subleaf = 0
    },
    {
        .leaf = 7,
        .subleaf = 0
    },
    {
        .leaf = 7,
        .subleaf = 1
    },
    {
        .leaf = 0xd,
        .subleaf = 0
    },
    {
        .leaf = 0xd,
        .subleaf = 1
    },
    {
        .leaf = UINT32_C(0x80000001),
        .subleaf = 0
    },
    {
        .leaf = UINT32_C(0x80000008),
        .subleaf = 0
    },
    {
        .leaf = UINT32_C(0x80000021),
        .subleaf = 0
    }
};

// Indexed by the architectural CPUID register and bit, without depending on the compiling cc's CPU-support builtins.
// CMOV is also required by the x86-64 baseline. OSXSAVE and OSPKE are enablement bits, in addition to the ISA flags.
static const char* const zen5_required[BUSTER_ZEN5_LEAF_COUNT][BUSTER_ZEN5_REGISTER_COUNT][BUSTER_ZEN5_REGISTER_BITS] =
{
    [BUSTER_ZEN5_LEAF_1] =
    {
        [BUSTER_ZEN5_ECX] =
        {
            [0] = "sse3",
            [1] = "pclmul",
            [9] = "ssse3",
            [12] = "fma",
            [13] = "cx16",
            [19] = "sse4.1",
            [20] = "sse4.2/crc32",
            [22] = "movbe",
            [23] = "popcnt",
            [25] = "aes",
            [26] = "xsave",
            [27] = "osxsave",
            [28] = "avx",
            [29] = "f16c",
            [30] = "rdrnd"
        },
        [BUSTER_ZEN5_EDX] =
        {
            [0] = "x87",
            [8] = "cx8",
            [15] = "cmov",
            [23] = "mmx",
            [24] = "fxsr",
            [25] = "sse",
            [26] = "sse2"
        }
    },
    [BUSTER_ZEN5_LEAF_7_0] =
    {
        [BUSTER_ZEN5_EBX] =
        {
            [0] = "fsgsbase",
            [3] = "bmi",
            [5] = "avx2",
            [8] = "bmi2",
            [10] = "invpcid",
            [16] = "avx512f",
            [17] = "avx512dq",
            [18] = "rdseed",
            [19] = "adx",
            [21] = "avx512ifma",
            [23] = "clflushopt",
            [24] = "clwb",
            [28] = "avx512cd",
            [29] = "sha",
            [30] = "avx512bw",
            [31] = "avx512vl"
        },
        [BUSTER_ZEN5_ECX] =
        {
            [1] = "avx512vbmi",
            [3] = "pku",
            [4] = "ospke",
            [6] = "avx512vbmi2",
            [7] = "shstk",
            [8] = "gfni",
            [9] = "vaes",
            [10] = "vpclmulqdq",
            [11] = "avx512vnni",
            [12] = "avx512bitalg",
            [14] = "avx512vpopcntdq",
            [22] = "rdpid",
            [27] = "movdiri",
            [28] = "movdir64b"
        },
        [BUSTER_ZEN5_EDX] =
        {
            [8] = "avx512vp2intersect"
        }
    },
    [BUSTER_ZEN5_LEAF_7_1] =
    {
        [BUSTER_ZEN5_EAX] =
        {
            [4] = "avxvnni",
            [5] = "avx512bf16"
        }
    },
    [BUSTER_ZEN5_LEAF_D_1] =
    {
        [BUSTER_ZEN5_EAX] =
        {
            [0] = "xsaveopt",
            [1] = "xsavec",
            [3] = "xsaves"
        }
    },
    [BUSTER_ZEN5_LEAF_EXT_1] =
    {
        [BUSTER_ZEN5_ECX] =
        {
            [0] = "sahf",
            [5] = "lzcnt",
            [6] = "sse4a",
            [8] = "prfchw",
            [29] = "mwaitx"
        },
        [BUSTER_ZEN5_EDX] =
        {
            [29] = "64bit"
        }
    },
    [BUSTER_ZEN5_LEAF_EXT_8] =
    {
        [BUSTER_ZEN5_EBX] =
        {
            [0] = "clzero",
            [4] = "rdpru",
            [9] = "wbnoinvd"
        }
    }
};

typedef struct Zen5Snapshot Zen5Snapshot;
struct Zen5Snapshot
{
    uint32_t values[BUSTER_ZEN5_LEAF_COUNT][BUSTER_ZEN5_REGISTER_COUNT];
    uint64_t xcr0;
    unsigned long hwcap2;
    bool xcr0_read;
};

#ifdef BUSTER_ZEN5_CAPABILITIES_TEST
static Zen5Snapshot zen5_fixture;
static uint32_t zen5_fixture_basic_max;
static uint32_t zen5_fixture_extended_max;
static uint32_t zen5_fixture_queries[BUSTER_ZEN5_LEAF_COUNT];
static uint32_t zen5_fixture_xcr0_reads;

static void zen5_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t values[BUSTER_ZEN5_REGISTER_COUNT])
{
    memset(values, 0, sizeof(uint32_t) * BUSTER_ZEN5_REGISTER_COUNT);
    if (leaf == 0)
    {
        values[BUSTER_ZEN5_EAX] = zen5_fixture_basic_max;
    }
    else if (leaf == UINT32_C(0x80000000))
    {
        values[BUSTER_ZEN5_EAX] = zen5_fixture_extended_max;
    }
    else
    {
        for (size_t i = 0; i < BUSTER_ZEN5_LEAF_COUNT; i++)
        {
            if (zen5_queries[i].leaf == leaf && zen5_queries[i].subleaf == subleaf)
            {
                memcpy(values, zen5_fixture.values[i], sizeof(zen5_fixture.values[i]));
                zen5_fixture_queries[i]++;
            }
        }
    }
}

static uint64_t zen5_xcr0(void)
{
    zen5_fixture_xcr0_reads++;
    return zen5_fixture.xcr0;
}

static unsigned long zen5_hwcap2(void)
{
    return zen5_fixture.hwcap2;
}
#else
static void zen5_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t values[BUSTER_ZEN5_REGISTER_COUNT])
{
    __asm__ volatile("cpuid" : "=a"(values[BUSTER_ZEN5_EAX]), "=b"(values[BUSTER_ZEN5_EBX]), "=c"(values[BUSTER_ZEN5_ECX]), "=d"(values[BUSTER_ZEN5_EDX]) : "a"(leaf), "c"(subleaf));
}

static uint64_t zen5_xcr0(void)
{
    uint32_t low;
    uint32_t high;
    __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    return ((uint64_t)high << 32) | low;
}

static unsigned long zen5_hwcap2(void)
{
    return getauxval(AT_HWCAP2);
}
#endif

static Zen5Snapshot zen5_snapshot(void)
{
    Zen5Snapshot snapshot = { 0 };
    uint32_t basic[BUSTER_ZEN5_REGISTER_COUNT];
    uint32_t extended[BUSTER_ZEN5_REGISTER_COUNT];
    zen5_cpuid(0, 0, basic);
    zen5_cpuid(UINT32_C(0x80000000), 0, extended);
    for (size_t i = 0; i < BUSTER_ZEN5_LEAF_COUNT; i++)
    {
        const uint32_t leaf = zen5_queries[i].leaf;
        const uint32_t subleaf = zen5_queries[i].subleaf;
        const uint32_t maximum = leaf < UINT32_C(0x80000000) ? basic[BUSTER_ZEN5_EAX] : extended[BUSTER_ZEN5_EAX];
        bool available = leaf <= maximum;
        if (leaf == 7 && subleaf != 0)
        {
            // Unsupported CPUID subleaves can return nonzero values: never infer their availability from their data.
            available &= subleaf <= snapshot.values[BUSTER_ZEN5_LEAF_7_0][BUSTER_ZEN5_EAX];
        }
        if (available)
        {
            zen5_cpuid(leaf, subleaf, snapshot.values[i]);
        }
    }
    const uint32_t xsave = (UINT32_C(1) << 26) | (UINT32_C(1) << 27);
    if ((snapshot.values[BUSTER_ZEN5_LEAF_1][BUSTER_ZEN5_ECX] & xsave) == xsave)
    {
        // XGETBV itself is illegal without both CPU XSAVE and OSXSAVE. No target instruction precedes this guard.
        snapshot.xcr0 = zen5_xcr0();
        snapshot.xcr0_read = true;
    }
    snapshot.hwcap2 = zen5_hwcap2();
    return snapshot;
}

static bool zen5_answer(FILE* report, const char* name, bool enabled)
{
    if (report != NULL)
    {
        fprintf(report, "%s\t%s\n", name, enabled ? "yes" : "no");
    }
    return enabled;
}

static bool zen5_check(const Zen5Snapshot* snapshot, FILE* report)
{
    bool qualified = true;
    for (size_t leaf = 0; leaf < BUSTER_ZEN5_LEAF_COUNT; leaf++)
    {
        for (size_t reg = 0; reg < BUSTER_ZEN5_REGISTER_COUNT; reg++)
        {
            const uint32_t available = snapshot->values[leaf][reg];
            for (size_t bit = 0; bit < BUSTER_ZEN5_REGISTER_BITS; bit++)
            {
                const char* const name = zen5_required[leaf][reg][bit];
                if (name != NULL)
                {
                    const bool enabled = (available & (UINT32_C(1) << bit)) != 0;
                    qualified &= zen5_answer(report, name, enabled);
                }
            }
        }
    }
    const bool amd_prefetchi = (snapshot->values[BUSTER_ZEN5_LEAF_EXT_21][BUSTER_ZEN5_EAX] & (UINT32_C(1) << 20)) != 0;
    const bool intel_prefetchi = (snapshot->values[BUSTER_ZEN5_LEAF_7_1][BUSTER_ZEN5_EDX] & (UINT32_C(1) << 14)) != 0;
    qualified &= zen5_answer(report, "prefetchi", amd_prefetchi || intel_prefetchi);
    // x87, XMM, YMM, opmask, upper ZMM halves, and ZMM16..31 must all be supported and saved across context switches.
    const uint64_t state = UINT64_C(0xe7);
    qualified &= zen5_answer(report, "xsave-state", (snapshot->values[BUSTER_ZEN5_LEAF_D_0][BUSTER_ZEN5_EAX] & state) == state);
    qualified &= zen5_answer(report, "os-xcr0-avx512", snapshot->xcr0_read && (snapshot->xcr0 & state) == state);
    qualified &= zen5_answer(report, "os-fsgsbase", (snapshot->hwcap2 & HWCAP2_FSGSBASE) != 0);
    return qualified;
}

#ifdef BUSTER_ZEN5_CAPABILITIES_TEST
static unsigned zen5_checks;
static unsigned zen5_failures;

static void zen5_expect(bool valid, const char* name)
{
    zen5_checks++;
    if (!valid)
    {
        fprintf(stderr, "FAIL: %s\n", name);
        zen5_failures++;
    }
}

static void zen5_reset(void)
{
    // Synthetic architectural snapshot, deliberately independent of zen5_required: only the documented bits exist.
    // Extra data remains populated when maximum leaves are lowered, to catch probing unsupported leaves/subleaves.
    const Zen5Snapshot complete =
    {
        .values =
        {
            [BUSTER_ZEN5_LEAF_1] =
            {
                [BUSTER_ZEN5_ECX] = UINT32_C(0x7ed83203),
                [BUSTER_ZEN5_EDX] = UINT32_C(0x07808101)
            },
            [BUSTER_ZEN5_LEAF_7_0] =
            {
                [BUSTER_ZEN5_EAX] = 1,
                [BUSTER_ZEN5_EBX] = UINT32_C(0xf1af0529),
                [BUSTER_ZEN5_ECX] = UINT32_C(0x18405fda),
                [BUSTER_ZEN5_EDX] = UINT32_C(0x00000100)
            },
            [BUSTER_ZEN5_LEAF_7_1] =
            {
                [BUSTER_ZEN5_EAX] = UINT32_C(0x00000030)
            },
            [BUSTER_ZEN5_LEAF_D_0] =
            {
                [BUSTER_ZEN5_EAX] = UINT32_C(0x000000e7)
            },
            [BUSTER_ZEN5_LEAF_D_1] =
            {
                [BUSTER_ZEN5_EAX] = UINT32_C(0x0000000b)
            },
            [BUSTER_ZEN5_LEAF_EXT_1] =
            {
                [BUSTER_ZEN5_ECX] = UINT32_C(0x20000161),
                [BUSTER_ZEN5_EDX] = UINT32_C(0x20000000)
            },
            [BUSTER_ZEN5_LEAF_EXT_8] =
            {
                [BUSTER_ZEN5_EBX] = UINT32_C(0x00000211)
            },
            [BUSTER_ZEN5_LEAF_EXT_21] =
            {
                [BUSTER_ZEN5_EAX] = UINT32_C(0x00100000)
            }
        },
        .xcr0 = UINT64_C(0xe7),
        .hwcap2 = HWCAP2_FSGSBASE,
        .xcr0_read = false
    };
    zen5_fixture = complete;
    zen5_fixture_basic_max = 0xd;
    zen5_fixture_extended_max = UINT32_C(0x80000021);
    memset(zen5_fixture_queries, 0, sizeof(zen5_fixture_queries));
    zen5_fixture_xcr0_reads = 0;
}

static void zen5_test(void)
{
    zen5_reset();
    Zen5Snapshot snapshot = zen5_snapshot();
    zen5_expect(zen5_check(&snapshot, NULL), "complete pinned target qualifies");
    zen5_expect(zen5_fixture_xcr0_reads == 1, "XCR0 read once after safe admission");

    // Each named CPUID requirement must affect the verdict, including all the extensions the vector probe omits.
    unsigned required = 0;
    for (size_t leaf = 0; leaf < BUSTER_ZEN5_LEAF_COUNT; leaf++)
    {
        for (size_t reg = 0; reg < BUSTER_ZEN5_REGISTER_COUNT; reg++)
        {
            for (size_t bit = 0; bit < BUSTER_ZEN5_REGISTER_BITS; bit++)
            {
                const char* const name = zen5_required[leaf][reg][bit];
                if (name != NULL)
                {
                    zen5_reset();
                    zen5_fixture.values[leaf][reg] &= ~(UINT32_C(1) << bit);
                    snapshot = zen5_snapshot();
                    zen5_expect(!zen5_check(&snapshot, NULL), name);
                    required++;
                }
            }
        }
    }
    zen5_expect(required == 67, "67 CPUID requirements plus PREFETCHI and OS state");

    const unsigned state_bits[] =
    {
        0,
        1,
        2,
        5,
        6,
        7
    };
    for (size_t i = 0; i < sizeof(state_bits) / sizeof(state_bits[0]); i++)
    {
        zen5_reset();
        zen5_fixture.xcr0 &= ~(UINT64_C(1) << state_bits[i]);
        snapshot = zen5_snapshot();
        zen5_expect(!zen5_check(&snapshot, NULL), "every required XCR0 state bit");
        zen5_reset();
        zen5_fixture.values[BUSTER_ZEN5_LEAF_D_0][BUSTER_ZEN5_EAX] &= ~(UINT32_C(1) << state_bits[i]);
        snapshot = zen5_snapshot();
        zen5_expect(!zen5_check(&snapshot, NULL), "every required CPU xstate support bit");
    }
    for (unsigned bit = 26; bit <= 27; bit++)
    {
        zen5_reset();
        zen5_fixture.values[BUSTER_ZEN5_LEAF_1][BUSTER_ZEN5_ECX] &= ~(UINT32_C(1) << bit);
        snapshot = zen5_snapshot();
        zen5_expect(!zen5_check(&snapshot, NULL) && zen5_fixture_xcr0_reads == 0, "no XGETBV without CPU and OS XSAVE");
    }
    zen5_reset();
    zen5_fixture.hwcap2 = 0;
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL), "FSGSBASE hardware alone is insufficient");

    zen5_reset();
    zen5_fixture_basic_max = 0;
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL) && zen5_fixture_queries[BUSTER_ZEN5_LEAF_1] == 0 && zen5_fixture_xcr0_reads == 0, "no basic feature leaf");
    zen5_reset();
    zen5_fixture_basic_max = 6;
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL) && zen5_fixture_queries[BUSTER_ZEN5_LEAF_7_0] == 0 && zen5_fixture_queries[BUSTER_ZEN5_LEAF_7_1] == 0, "no structured feature leaf");
    zen5_reset();
    zen5_fixture.values[BUSTER_ZEN5_LEAF_7_0][BUSTER_ZEN5_EAX] = 0;
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL) && zen5_fixture_queries[BUSTER_ZEN5_LEAF_7_1] == 0, "unadvertised subleaf's populated bits are ignored");
    zen5_reset();
    zen5_fixture_basic_max = 0xc;
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL) && zen5_fixture_queries[BUSTER_ZEN5_LEAF_D_0] == 0 && zen5_fixture_queries[BUSTER_ZEN5_LEAF_D_1] == 0, "no extended state enumeration");
    zen5_reset();
    zen5_fixture_extended_max = UINT32_C(0x80000000);
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL) && zen5_fixture_queries[BUSTER_ZEN5_LEAF_EXT_1] == 0, "no extended features");
    zen5_reset();
    zen5_fixture_extended_max = UINT32_C(0x80000007);
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL) && zen5_fixture_queries[BUSTER_ZEN5_LEAF_EXT_8] == 0, "no AMD memory features");
    zen5_reset();
    zen5_fixture_extended_max = UINT32_C(0x80000020);
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL) && zen5_fixture_queries[BUSTER_ZEN5_LEAF_EXT_21] == 0, "no AMD PREFETCHI leaf");

    zen5_reset();
    zen5_fixture.values[BUSTER_ZEN5_LEAF_EXT_21][BUSTER_ZEN5_EAX] = 0;
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL), "neither PREFETCHI advertisement");
    zen5_fixture.values[BUSTER_ZEN5_LEAF_7_1][BUSTER_ZEN5_EDX] = UINT32_C(1) << 14;
    snapshot = zen5_snapshot();
    zen5_expect(zen5_check(&snapshot, NULL), "alternate architectural PREFETCHI advertisement");
    zen5_fixture.values[BUSTER_ZEN5_LEAF_7_0][BUSTER_ZEN5_EAX] = 0;
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL), "PREFETCHI cannot come from an unadvertised subleaf");

    // A vector-target-compatible host can still lack the Zen 5 additions. This must not admit running the target binaries.
    zen5_reset();
    zen5_fixture.values[BUSTER_ZEN5_LEAF_7_0][BUSTER_ZEN5_EDX] = 0;
    zen5_fixture.values[BUSTER_ZEN5_LEAF_7_1][BUSTER_ZEN5_EAX] = 0;
    zen5_fixture.values[BUSTER_ZEN5_LEAF_EXT_21][BUSTER_ZEN5_EAX] = 0;
    snapshot = zen5_snapshot();
    zen5_expect(!zen5_check(&snapshot, NULL), "vector eligibility is not znver5 eligibility");

    FILE* report = tmpfile();
    zen5_expect(report != NULL, "diagnostic report file");
    if (report != NULL)
    {
        zen5_reset();
        zen5_fixture.values[BUSTER_ZEN5_LEAF_7_0][BUSTER_ZEN5_ECX] &= ~(UINT32_C(1) << 9);
        snapshot = zen5_snapshot();
        zen5_expect(!zen5_check(&snapshot, report), "missing VAES rejects with a report");
        rewind(report);
        char line[128];
        unsigned rows = 0;
        unsigned absent = 0;
        bool named = false;
        while (fgets(line, sizeof(line), report) != NULL)
        {
            rows++;
            absent += strstr(line, "\tno\n") != NULL;
            named |= strcmp(line, "vaes\tno\n") == 0;
        }
        zen5_expect(!ferror(report) && rows == 71 && absent == 1 && named, "report names every requirement and the missing capability");
        zen5_expect(fclose(report) == 0, "diagnostic report close");
    }
}

int main(void)
{
    zen5_test();
    printf("zen5-capabilities: %u checks, %u failures\n", zen5_checks, zen5_failures);
    return zen5_failures == 0 ? 0 : 1;
}
#else
int main(int argc, char** argv)
{
    BUSTER_UNUSED(argv);
    int status = 2;
    if (argc != 1)
    {
        fprintf(stderr, "usage: zen5-capabilities (no options; probes this CPU and OS for Clang 23.1.4 -march=znver5)\n");
    }
    else
    {
        const Zen5Snapshot snapshot = zen5_snapshot();
        const bool qualified = zen5_check(&snapshot, stdout);
        const bool written = fflush(stdout) == 0;
        status = qualified && written ? 0 : 1;
    }
    return status;
}
#endif
