// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4271: the C producer carries each function's target into Tier 0, and both tiers select AVX-512F's unsigned
// truncations at their actual result width. The subject and Clang oracle are separate objects under FENV_ACCESS;
// the runner compares results and all exception flags for register and loaded operands at both unsigned limits.
// The supervisor runs both tiers at x86-64-v4 and at AVX-512F without AVX512VL. Baseline-target fallbacks have the
// backend's unit coverage; these driver cases exercise the target handoff that a hand-built typed stream cannot.

#define BUSTER_TRUNC_CASES(X) \
    X(f32_u32, float, unsigned, trunc_single_bits) \
    X(f32_u64, float, unsigned long long, trunc_single_bits) \
    X(f64_u32, double, unsigned, trunc_double_bits) \
    X(f64_u64, double, unsigned long long, trunc_double_bits)

#if defined(BUSTER_TRUNC_SUBJECT) || defined(BUSTER_TRUNC_ORACLE)

#pragma STDC FENV_ACCESS ON

#define BUSTER_TRUNC_DEFINE(prefix, name, F, U) \
    __attribute__((noinline)) U prefix##_##name(F value) \
    { \
        return (U)value; \
    } \
    __attribute__((noinline)) U prefix##_##name##_load(const F* value) \
    { \
        return (U)*value; \
    }

#if defined(BUSTER_TRUNC_SUBJECT)
#define BUSTER_TRUNC_EXPAND(name, F, U, bits) BUSTER_TRUNC_DEFINE(subject, name, F, U)
#else
#define BUSTER_TRUNC_EXPAND(name, F, U, bits) BUSTER_TRUNC_DEFINE(oracle, name, F, U)
#endif
BUSTER_TRUNC_CASES(BUSTER_TRUNC_EXPAND)
#undef BUSTER_TRUNC_EXPAND
#undef BUSTER_TRUNC_DEFINE

#elif defined(BUSTER_TRUNC_MAIN)

#include <fenv.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#pragma STDC FENV_ACCESS ON

#define BUSTER_TRUNC_DECLARE(prefix, name, F, U) \
    U prefix##_##name(F value); \
    U prefix##_##name##_load(const F* value);
#define BUSTER_TRUNC_DECLARATIONS(name, F, U, bits) \
    BUSTER_TRUNC_DECLARE(subject, name, F, U) \
    BUSTER_TRUNC_DECLARE(oracle, name, F, U)
BUSTER_TRUNC_CASES(BUSTER_TRUNC_DECLARATIONS)
#undef BUSTER_TRUNC_DECLARATIONS
#undef BUSTER_TRUNC_DECLARE

// Zeros, a subnormal, fractions on both sides of zero, -1, the values around 2^32 and 2^64, -2^63, infinities,
// quiet NaNs and signaling NaNs. memcpy preserves every operand's exact representation without evaluating it.
static const uint32_t trunc_single_bits[] = {
    0x00000000u,
    0x80000000u,
    0x00000001u,
    0x3f400000u,
    0xbf400000u,
    0xbf800000u,
    0x40600000u,
    0x4f7fffffu,
    0x4f800000u,
    0x4f800001u,
    0x5effffffu,
    0x5f000000u,
    0x5f7fffffu,
    0x5f800000u,
    0x5f800001u,
    0xdf000000u,
    0x7f800000u,
    0xff800000u,
    0x7fc00001u,
    0xffc00001u,
    0x7f800001u,
    0xff800001u,
};

static const uint64_t trunc_double_bits[] = {
    UINT64_C(0x0000000000000000),
    UINT64_C(0x8000000000000000),
    UINT64_C(0x0000000000000001),
    UINT64_C(0x3fe8000000000000),
    UINT64_C(0xbfe8000000000000),
    UINT64_C(0xbff0000000000000),
    UINT64_C(0x400c000000000000),
    UINT64_C(0x41efffffffe00000),
    UINT64_C(0x41efffffffffffff),
    UINT64_C(0x41f0000000000000),
    UINT64_C(0x41f0000000000001),
    UINT64_C(0x43dfffffffffffff),
    UINT64_C(0x43e0000000000000),
    UINT64_C(0x43efffffffffffff),
    UINT64_C(0x43f0000000000000),
    UINT64_C(0x43f0000000000001),
    UINT64_C(0xc3e0000000000000),
    UINT64_C(0x7ff0000000000000),
    UINT64_C(0xfff0000000000000),
    UINT64_C(0x7ff8000000000001),
    UINT64_C(0xfff8000000000001),
    UINT64_C(0x7ff0000000000001),
    UINT64_C(0xfff0000000000001),
};

#define BUSTER_TRUNC_CHECK(name, F, U, bits) \
    static unsigned trunc_check_##name(void) \
    { \
        unsigned failures = 0; \
        for (unsigned i = 0; i < sizeof(bits) / sizeof(bits[0]); i += 1) \
        { \
            F value; \
            memcpy(&value, &bits[i], sizeof(value)); \
            for (unsigned loaded = 0; loaded < 2; loaded += 1) \
            { \
                const bool subject_cleared = feclearexcept(FE_ALL_EXCEPT) == 0; \
                const U actual = loaded != 0 ? subject_##name##_load(&value) : subject_##name(value); \
                const int actual_flags = fetestexcept(FE_ALL_EXCEPT); \
                const bool oracle_cleared = feclearexcept(FE_ALL_EXCEPT) == 0; \
                const U expected = loaded != 0 ? oracle_##name##_load(&value) : oracle_##name(value); \
                const int expected_flags = fetestexcept(FE_ALL_EXCEPT); \
                if (!subject_cleared || !oracle_cleared || actual != expected || actual_flags != expected_flags) \
                { \
                    fprintf(stderr, #name " load=%u bits=%llx: result=%llx flags=%x; clang result=%llx flags=%x\n", \
                            loaded, (unsigned long long)bits[i], (unsigned long long)actual, actual_flags, \
                            (unsigned long long)expected, expected_flags); \
                    failures += 1; \
                } \
            } \
        } \
        return failures; \
    }
BUSTER_TRUNC_CASES(BUSTER_TRUNC_CHECK)
#undef BUSTER_TRUNC_CHECK

int main(void)
{
    fenv_t saved;
    const bool saved_ok = fegetenv(&saved) == 0;
    unsigned failures = saved_ok ? 0 : 1;
    static const int modes[] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO };
    for (unsigned mode = 0; saved_ok && mode < sizeof(modes) / sizeof(modes[0]); mode += 1)
    {
        failures += fesetround(modes[mode]) != 0 ? 1u : 0u;
#define BUSTER_TRUNC_RUN(name, F, U, bits) failures += trunc_check_##name();
        BUSTER_TRUNC_CASES(BUSTER_TRUNC_RUN)
#undef BUSTER_TRUNC_RUN
    }
    if (saved_ok)
    {
        failures += fesetenv(&saved) != 0 ? 1u : 0u;
    }
    printf("unsigned floating truncation results and exceptions against Clang: %s (%u mismatches)\n", failures == 0 ? "pass" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}

#else

#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static bool trunc_run(char* const arguments[])
{
    const pid_t child = fork();
    bool valid = child >= 0;
    if (child == 0)
    {
        alarm(120);
        execvp(arguments[0], arguments);
        perror(arguments[0]);
        _exit(127);
    }
    if (child > 0)
    {
        int status = 0;
        pid_t waited;
        do
        {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        valid = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    if (!valid)
    {
        fprintf(stderr, "unsigned truncation command failed: %s\n", arguments[0]);
    }
    return valid;
}

int main(int argc, char** argv)
{
    bool valid = argc == 3;
    if (!valid)
    {
        fprintf(stderr, "usage: %s BUSTER_COMPILER CLANG (from the repository root)\n", argv[0]);
    }
    char directory[] = "/tmp/buster-unsigned-truncation-XXXXXX";
    const bool created = valid && mkdtemp(directory) != NULL;
    valid = valid && created;
    char subject[128];
    char oracle[128];
    char runner[128];
    char program[128];
    // The fixed prefix and suffixes fit each bounded path buffer.
    snprintf(subject, sizeof(subject), "%s/subject.o", directory);
    snprintf(oracle, sizeof(oracle), "%s/oracle.o", directory);
    snprintf(runner, sizeof(runner), "%s/main.o", directory);
    snprintf(program, sizeof(program), "%s/program", directory);
    char source[] = "tests/driver/float_unsigned_truncation.c";
    if (valid)
    {
        char* main_unit[] = { argv[2], "-std=c17", "-O2", "-DBUSTER_TRUNC_MAIN", "-c", source, "-o", runner, NULL };
        valid = trunc_run(main_unit);
    }
    static char* const targets[][4] = {
        { "-march=x86-64-v4", NULL, NULL, NULL },
        { "-march=x86-64-v3", "-mavx512f", "-mno-avx512vl", NULL },
    };
    for (unsigned target = 0; valid && target < sizeof(targets) / sizeof(targets[0]); target += 1)
    {
        unlink(oracle);
        char* oracle_unit[16] = { argv[2], "-std=c17", "-O2", "-DBUSTER_TRUNC_ORACLE", "-c", source, "-o", oracle };
        unsigned option = 8;
        for (unsigned i = 0; targets[target][i] != NULL; i += 1)
        {
            oracle_unit[option++] = targets[target][i];
        }
        oracle_unit[option] = NULL;
        valid = trunc_run(oracle_unit);
        for (unsigned tier = 0; valid && tier < 2; tier += 1)
        {
            // A failed command cannot reuse the previous combination's outputs.
            unlink(subject);
            unlink(program);
            char* compile[24] = { argv[1], "--no-tape", "--lanes", "1", "-std=c17", "-DBUSTER_TRUNC_SUBJECT", "-c", source, "-o", subject };
            option = 10;
            for (unsigned i = 0; targets[target][i] != NULL; i += 1)
            {
                compile[option++] = targets[target][i];
            }
            if (tier != 0)
            {
                compile[option++] = "--tier1";
                compile[option++] = "--tier1-strict";
                compile[option++] = "--verify";
            }
            compile[option] = NULL;
            char* link[] = { argv[2], runner, oracle, subject, "-lm", "-o", program, NULL };
            char* execute[] = { program, NULL };
            valid = trunc_run(compile) && trunc_run(link) && trunc_run(execute);
            printf("unsigned truncation Tier %u, %s: %s\n", tier, target == 0 ? "x86-64-v4" : "AVX-512F without VL", valid ? "pass" : "FAIL");
        }
    }
    if (valid)
    {
        unlink(subject);
        unlink(oracle);
        unlink(runner);
        unlink(program);
        valid = rmdir(directory) == 0;
    }
    if (!valid && created)
    {
        fprintf(stderr, "unsigned truncation regression artifacts retained in %s\n", directory);
    }
    return valid ? 0 : 1;
}

#endif
