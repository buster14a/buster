// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4233 and #4270: compile this original fixture's SUBJECT by Buster's Tier 0 and Tier 1 and the same functions as its
// ORACLE by Clang, both under FENV_ACCESS, and run both from its MAIN, Clang's too, on the same operands. C's <, <=, > and >= are IEC 60559's
// signaling comparisons, which raise invalid for a quiet NaN operand too, and == and != its quiet ones, which raise it
// for a signaling NaN alone (C23 F.3), as are the comparison macros isgreater to isunordered (7.12.17), whose lowering
// guards the relational comparison with quiet self-comparisons. For float, double and long double, each of the six
// operators and the six macros is a value, a branch, a negated branch, a select of integers and a negated one, a
// comparison with a load on either side as a value, a branch and a select (Tier 1 folds the load into the comparison on
// the side its operand order allows), and a select of floating values. Each function runs on every pair of operands
// (quiet and signaling NaNs of both signs, infinities, zeros of both signs, finite and subnormal values): its result and
// its exceptions (fetestexcept of FE_ALL_EXCEPT after feclearexcept) must be Clang's, and its invalid flag IEC 60559's,
// from the operands' kinds alone. The supervisor compiles the subject through --no-tape and strict verified Tier 1 at
// x86-64 and at x86-64-v4, and GNU objdump must find no quiet comparison (ucomis*, fucomi*) in a relational operator's
// functions and no signaling one (comis*, fcomi*) in an equality's.

// A case's comparison of a and b, the operator's or the macro's.
#define BUSTER_FX_EQ(a, b) ((a) == (b))
#define BUSTER_FX_NE(a, b) ((a) != (b))
#define BUSTER_FX_LT(a, b) ((a) < (b))
#define BUSTER_FX_LE(a, b) ((a) <= (b))
#define BUSTER_FX_GT(a, b) ((a) > (b))
#define BUSTER_FX_GE(a, b) ((a) >= (b))

// Each case's type's letter and type, its name, its comparison, and its kind: 0 an equality, quiet; 1 a relational
// operator, signaling; 2 a comparison macro, quiet, whose code has both kinds of comparison.
#define BUSTER_FX_TYPE_CASES(X, t, T) \
    X(t, T, eq, BUSTER_FX_EQ, 0) \
    X(t, T, ne, BUSTER_FX_NE, 0) \
    X(t, T, lt, BUSTER_FX_LT, 1) \
    X(t, T, le, BUSTER_FX_LE, 1) \
    X(t, T, gt, BUSTER_FX_GT, 1) \
    X(t, T, ge, BUSTER_FX_GE, 1) \
    X(t, T, isgreater, __builtin_isgreater, 2) \
    X(t, T, isgreaterequal, __builtin_isgreaterequal, 2) \
    X(t, T, isless, __builtin_isless, 2) \
    X(t, T, islessequal, __builtin_islessequal, 2) \
    X(t, T, islessgreater, __builtin_islessgreater, 2) \
    X(t, T, isunordered, __builtin_isunordered, 2)

#define BUSTER_FX_CASES(X) \
    BUSTER_FX_TYPE_CASES(X, f, float) \
    BUSTER_FX_TYPE_CASES(X, d, double) \
    BUSTER_FX_TYPE_CASES(X, l, long double)

// The functions of one case, `prefix` the subject's or the oracle's, `taken` its count of the branches' taken arms,
// whose observable increment keeps them branches under #1382's if-conversion.
#define BUSTER_FX_DEFINE(prefix, taken, t, T, name, op) \
    __attribute__((noinline)) int prefix##_##t##_##name##_value(T a, T b) \
    { \
        return op(a, b); \
    } \
    __attribute__((noinline)) long prefix##_##t##_##name##_branch(T a, T b) \
    { \
        long result = 11; \
        if (op(a, b)) \
        { \
            result = 7; \
            taken += 1; \
        } \
        return result; \
    } \
    __attribute__((noinline)) long prefix##_##t##_##name##_not_branch(T a, T b) \
    { \
        long result = 11; \
        if (!op(a, b)) \
        { \
            result = 7; \
            taken += 1; \
        } \
        return result; \
    } \
    __attribute__((noinline)) long prefix##_##t##_##name##_select(T a, T b, long x, long y) \
    { \
        return op(a, b) ? x : y; \
    } \
    __attribute__((noinline)) long prefix##_##t##_##name##_not_select(T a, T b, long x, long y) \
    { \
        return !op(a, b) ? x : y; \
    } \
    __attribute__((noinline)) int prefix##_##t##_##name##_load_left(const T* p, T b) \
    { \
        return op(*p, b); \
    } \
    __attribute__((noinline)) int prefix##_##t##_##name##_load_right(T a, const T* p) \
    { \
        return op(a, *p); \
    } \
    __attribute__((noinline)) long prefix##_##t##_##name##_load_branch_left(const T* p, T b) \
    { \
        long result = 11; \
        if (op(*p, b)) \
        { \
            result = 7; \
            taken += 1; \
        } \
        return result; \
    } \
    __attribute__((noinline)) long prefix##_##t##_##name##_load_branch_right(T a, const T* p) \
    { \
        long result = 11; \
        if (op(a, *p)) \
        { \
            result = 7; \
            taken += 1; \
        } \
        return result; \
    } \
    __attribute__((noinline)) long prefix##_##t##_##name##_load_select_left(const T* p, T b, long x, long y) \
    { \
        return op(*p, b) ? x : y; \
    } \
    __attribute__((noinline)) long prefix##_##t##_##name##_load_select_right(T a, const T* p, long x, long y) \
    { \
        return op(a, *p) ? x : y; \
    } \
    __attribute__((noinline)) T prefix##_##t##_##name##_blend(T a, T b, T x, T y) \
    { \
        return op(a, b) ? x : y; \
    }

#if defined(BUSTER_TIER1_FLOAT_EXCEPTIONS_SUBJECT)

#pragma STDC FENV_ACCESS ON

volatile unsigned long subject_taken;

#define BUSTER_FX_SUBJECT(t, T, name, op, kind) BUSTER_FX_DEFINE(subject, subject_taken, t, T, name, op)
BUSTER_FX_CASES(BUSTER_FX_SUBJECT)
#undef BUSTER_FX_SUBJECT

#elif defined(BUSTER_TIER1_FLOAT_EXCEPTIONS_ORACLE)

#pragma STDC FENV_ACCESS ON

volatile unsigned long oracle_taken;

#define BUSTER_FX_ORACLE(t, T, name, op, kind) BUSTER_FX_DEFINE(oracle, oracle_taken, t, T, name, op)
BUSTER_FX_CASES(BUSTER_FX_ORACLE)
#undef BUSTER_FX_ORACLE

#elif defined(BUSTER_TIER1_FLOAT_EXCEPTIONS_MAIN)

#include <fenv.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#pragma STDC FENV_ACCESS ON

#define BUSTER_FX_DECLARE_ONE(prefix, t, T, name) \
    int prefix##_##t##_##name##_value(T a, T b); \
    long prefix##_##t##_##name##_branch(T a, T b); \
    long prefix##_##t##_##name##_not_branch(T a, T b); \
    long prefix##_##t##_##name##_select(T a, T b, long x, long y); \
    long prefix##_##t##_##name##_not_select(T a, T b, long x, long y); \
    int prefix##_##t##_##name##_load_left(const T* p, T b); \
    int prefix##_##t##_##name##_load_right(T a, const T* p); \
    long prefix##_##t##_##name##_load_branch_left(const T* p, T b); \
    long prefix##_##t##_##name##_load_branch_right(T a, const T* p); \
    long prefix##_##t##_##name##_load_select_left(const T* p, T b, long x, long y); \
    long prefix##_##t##_##name##_load_select_right(T a, const T* p, long x, long y); \
    T prefix##_##t##_##name##_blend(T a, T b, T x, T y);
#define BUSTER_FX_DECLARE(t, T, name, op, kind) \
    BUSTER_FX_DECLARE_ONE(subject, t, T, name) \
    BUSTER_FX_DECLARE_ONE(oracle, t, T, name)
BUSTER_FX_CASES(BUSTER_FX_DECLARE)
#undef BUSTER_FX_DECLARE
#undef BUSTER_FX_DECLARE_ONE

extern volatile unsigned long subject_taken;
extern volatile unsigned long oracle_taken;

// An operand's kind from its bits: 0 a number or an infinity, 1 a quiet NaN, 2 a signaling one.
static unsigned fx_kind_f(const float* value)
{
    uint32_t bits;
    memcpy(&bits, value, sizeof(bits));
    const bool nan = (bits & 0x7f800000u) == 0x7f800000u && (bits & 0x007fffffu) != 0;
    return nan ? ((bits & 0x00400000u) != 0 ? 1u : 2u) : 0u;
}

static unsigned fx_kind_d(const double* value)
{
    uint64_t bits;
    memcpy(&bits, value, sizeof(bits));
    const bool nan = (bits & UINT64_C(0x7ff0000000000000)) == UINT64_C(0x7ff0000000000000) && (bits & UINT64_C(0x000fffffffffffff)) != 0;
    return nan ? ((bits & UINT64_C(0x0008000000000000)) != 0 ? 1u : 2u) : 0u;
}

// x87's extended format: the significand's explicit integer bit 63, its quiet bit 62.
static unsigned fx_kind_l(const long double* value)
{
    uint64_t significand;
    uint16_t exponent;
    memcpy(&significand, value, sizeof(significand));
    memcpy(&exponent, (const unsigned char*)value + 8, sizeof(exponent));
    const bool nan = (exponent & 0x7fffu) == 0x7fffu && (significand & UINT64_C(0x7fffffffffffffff)) != 0;
    return nan ? ((significand & UINT64_C(0x4000000000000000)) != 0 ? 1u : 2u) : 0u;
}

// The bytes a floating value's bits occupy, its padding past them left out.
static const unsigned fx_bytes_f = 4;
static const unsigned fx_bytes_d = 8;
static const unsigned fx_bytes_l = 10;

static float fx_float(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static double fx_double(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static long double fx_extended(uint16_t exponent, uint64_t significand)
{
    long double value;
    memset(&value, 0, sizeof(value));
    memcpy(&value, &significand, sizeof(significand));
    memcpy((unsigned char*)&value + 8, &exponent, sizeof(exponent));
    return value;
}

#define BUSTER_FX_OPERANDS 13u

static float fx_values_f[BUSTER_FX_OPERANDS];
static double fx_values_d[BUSTER_FX_OPERANDS];
static long double fx_values_l[BUSTER_FX_OPERANDS];

// The same kinds at each precision, from their bits so that no conversion quiets a signaling NaN: a quiet NaN, a
// negative one with a payload, a signaling NaN, a negative one, the infinities, the zeros, 1, -1, 2.5, the least
// subnormal and the largest finite value.
static void fx_fill(void)
{
    static const uint32_t singles[BUSTER_FX_OPERANDS] = {
        0x7fc00000u,
        0xffc01234u,
        0x7f800001u,
        0xffa00000u,
        0x7f800000u,
        0xff800000u,
        0x00000000u,
        0x80000000u,
        0x3f800000u,
        0xbf800000u,
        0x40200000u,
        0x00000001u,
        0x7f7fffffu,
    };
    static const uint64_t doubles[BUSTER_FX_OPERANDS] = {
        UINT64_C(0x7ff8000000000000),
        UINT64_C(0xfff8000000001234),
        UINT64_C(0x7ff0000000000001),
        UINT64_C(0xfff4000000000000),
        UINT64_C(0x7ff0000000000000),
        UINT64_C(0xfff0000000000000),
        UINT64_C(0x0000000000000000),
        UINT64_C(0x8000000000000000),
        UINT64_C(0x3ff0000000000000),
        UINT64_C(0xbff0000000000000),
        UINT64_C(0x4004000000000000),
        UINT64_C(0x0000000000000001),
        UINT64_C(0x7fefffffffffffff),
    };
    static const uint16_t exponents[BUSTER_FX_OPERANDS] = {
        0x7fff,
        0xffff,
        0x7fff,
        0xffff,
        0x7fff,
        0xffff,
        0x0000,
        0x8000,
        0x3fff,
        0xbfff,
        0x4000,
        0x0000,
        0x7ffe,
    };
    static const uint64_t significands[BUSTER_FX_OPERANDS] = {
        UINT64_C(0xc000000000000000),
        UINT64_C(0xc000000000001234),
        UINT64_C(0x8000000000000001),
        UINT64_C(0xa000000000000000),
        UINT64_C(0x8000000000000000),
        UINT64_C(0x8000000000000000),
        UINT64_C(0x0000000000000000),
        UINT64_C(0x0000000000000000),
        UINT64_C(0x8000000000000000),
        UINT64_C(0x8000000000000000),
        UINT64_C(0xa000000000000000),
        UINT64_C(0x0000000000000001),
        UINT64_C(0xffffffffffffffff),
    };
    for (unsigned i = 0; i < BUSTER_FX_OPERANDS; i += 1)
    {
        fx_values_f[i] = fx_float(singles[i]);
        fx_values_d[i] = fx_double(doubles[i]);
        fx_values_l[i] = fx_extended(exponents[i], significands[i]);
    }
}

static unsigned fx_failures;

// One call of the subject's function and the oracle's: the same result, the same exceptions, the same count of taken
// arms, and invalid exactly where IEC 60559's comparison raises it.
static void fx_expect(const char* function, unsigned i, unsigned j, bool same, int subject_flags, int oracle_flags, bool invalid, bool counted)
{
    const bool raised = (subject_flags & FE_INVALID) != 0;
    const bool valid = same && subject_flags == oracle_flags && raised == invalid && counted;
    if (!valid && fx_failures < 40)
    {
        fprintf(stderr, "float exceptions %s(%u, %u): result %s, exceptions %#x (Clang's %#x), invalid %d (IEC 60559's %d), taken arms %s\n", function, i, j,
                same ? "Clang's" : "DIFFERS", (unsigned)subject_flags, (unsigned)oracle_flags, raised, invalid, counted ? "Clang's" : "DIFFER");
    }
    fx_failures += valid ? 0u : 1u;
}

// Calls `subject` and `oracle` with the same arguments, each between feclearexcept and fetestexcept.
#define BUSTER_FX_CALL(function, type, subject, oracle, i, j, invalid) \
    do \
    { \
        const unsigned long subject_before = subject_taken; \
        const unsigned long oracle_before = oracle_taken; \
        feclearexcept(FE_ALL_EXCEPT); \
        const type subject_result = subject; \
        const int subject_flags = fetestexcept(FE_ALL_EXCEPT); \
        feclearexcept(FE_ALL_EXCEPT); \
        const type oracle_result = oracle; \
        const int oracle_flags = fetestexcept(FE_ALL_EXCEPT); \
        const bool counted = subject_taken - subject_before == oracle_taken - oracle_before; \
        fx_expect(function, i, j, subject_result == oracle_result, subject_flags, oracle_flags, invalid, counted); \
    } while (0)

// Every pair of a case's operands through each of its functions.
#define BUSTER_FX_CHECK(t, T, name, op, kind) \
    static void fx_check_##t##_##name(void) \
    { \
        const T* values = fx_values_##t; \
        const T chosen = values[8]; \
        const T other = values[9]; \
        for (unsigned i = 0; i < BUSTER_FX_OPERANDS; i += 1) \
        { \
            for (unsigned j = 0; j < BUSTER_FX_OPERANDS; j += 1) \
            { \
                const unsigned left = fx_kind_##t(&values[i]); \
                const unsigned right = fx_kind_##t(&values[j]); \
                const bool invalid = (kind) == 1 ? left != 0 || right != 0 : left == 2 || right == 2; \
                const T a = values[i]; \
                const T b = values[j]; \
                BUSTER_FX_CALL(#t "_" #name "_value", int, subject_##t##_##name##_value(a, b), oracle_##t##_##name##_value(a, b), i, j, invalid); \
                BUSTER_FX_CALL(#t "_" #name "_branch", long, subject_##t##_##name##_branch(a, b), oracle_##t##_##name##_branch(a, b), i, j, invalid); \
                BUSTER_FX_CALL(#t "_" #name "_not_branch", long, subject_##t##_##name##_not_branch(a, b), oracle_##t##_##name##_not_branch(a, b), i, j, invalid); \
                BUSTER_FX_CALL(#t "_" #name "_select", long, subject_##t##_##name##_select(a, b, 3, 5), oracle_##t##_##name##_select(a, b, 3, 5), i, j, invalid); \
                BUSTER_FX_CALL(#t "_" #name "_not_select", long, subject_##t##_##name##_not_select(a, b, 3, 5), oracle_##t##_##name##_not_select(a, b, 3, 5), i, j, \
                               invalid); \
                BUSTER_FX_CALL(#t "_" #name "_load_left", int, subject_##t##_##name##_load_left(&values[i], b), oracle_##t##_##name##_load_left(&values[i], b), i, j, \
                               invalid); \
                BUSTER_FX_CALL(#t "_" #name "_load_right", int, subject_##t##_##name##_load_right(a, &values[j]), oracle_##t##_##name##_load_right(a, &values[j]), i, \
                               j, invalid); \
                BUSTER_FX_CALL(#t "_" #name "_load_branch_left", long, subject_##t##_##name##_load_branch_left(&values[i], b), \
                               oracle_##t##_##name##_load_branch_left(&values[i], b), i, j, invalid); \
                BUSTER_FX_CALL(#t "_" #name "_load_branch_right", long, subject_##t##_##name##_load_branch_right(a, &values[j]), \
                               oracle_##t##_##name##_load_branch_right(a, &values[j]), i, j, invalid); \
                BUSTER_FX_CALL(#t "_" #name "_load_select_left", long, subject_##t##_##name##_load_select_left(&values[i], b, 3, 5), \
                               oracle_##t##_##name##_load_select_left(&values[i], b, 3, 5), i, j, invalid); \
                BUSTER_FX_CALL(#t "_" #name "_load_select_right", long, subject_##t##_##name##_load_select_right(a, &values[j], 3, 5), \
                               oracle_##t##_##name##_load_select_right(a, &values[j], 3, 5), i, j, invalid); \
                { \
                    const unsigned long subject_before = subject_taken; \
                    const unsigned long oracle_before = oracle_taken; \
                    feclearexcept(FE_ALL_EXCEPT); \
                    const T subject_result = subject_##t##_##name##_blend(a, b, chosen, other); \
                    const int subject_flags = fetestexcept(FE_ALL_EXCEPT); \
                    feclearexcept(FE_ALL_EXCEPT); \
                    const T oracle_result = oracle_##t##_##name##_blend(a, b, chosen, other); \
                    const int oracle_flags = fetestexcept(FE_ALL_EXCEPT); \
                    const bool counted = subject_taken - subject_before == oracle_taken - oracle_before; \
                    const bool same = memcmp(&subject_result, &oracle_result, fx_bytes_##t) == 0; \
                    fx_expect(#t "_" #name "_blend", i, j, same, subject_flags, oracle_flags, invalid, counted); \
                } \
            } \
        } \
    }
BUSTER_FX_CASES(BUSTER_FX_CHECK)
#undef BUSTER_FX_CHECK

int main(void)
{
    fx_fill();
#define BUSTER_FX_RUN(t, T, name, op, kind) fx_check_##t##_##name();
    BUSTER_FX_CASES(BUSTER_FX_RUN)
#undef BUSTER_FX_RUN
    printf("Floating comparisons' exceptions against Clang and IEC 60559: %s (%u mismatches)\n", fx_failures == 0 ? "pass" : "FAIL", fx_failures);
    return fx_failures == 0 ? 0 : 1;
}

#else

#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static bool fx_run(char* const arguments[], const char* output)
{
    const pid_t child = fork();
    bool valid = child >= 0;
    if (child == 0)
    {
        if (output != NULL)
        {
            const int descriptor = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (descriptor < 0 || dup2(descriptor, STDOUT_FILENO) < 0)
            {
                perror("float exceptions output");
                _exit(126);
            }
            close(descriptor);
        }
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
        fprintf(stderr, "float exceptions command failed: %s\n", arguments[0]);
    }
    return valid;
}

// The subject's functions, each a case's, of its kind: an equality, a relational operator or a comparison macro.
static const char* const fx_contexts[] = {
    "value",
    "branch",
    "not_branch",
    "select",
    "not_select",
    "load_left",
    "load_right",
    "load_branch_left",
    "load_branch_right",
    "load_select_left",
    "load_select_right",
    "blend",
};

static const struct
{
    const char* name;
    unsigned kind;
} fx_operators[] = {
#define BUSTER_FX_OPERATOR(t, T, name, op, kind) { "subject_" #t "_" #name "_", kind },
    BUSTER_FX_CASES(BUSTER_FX_OPERATOR)
#undef BUSTER_FX_OPERATOR
};

#define BUSTER_FX_CONTEXTS (sizeof(fx_contexts) / sizeof(fx_contexts[0]))
#define BUSTER_FX_OPERATORS (sizeof(fx_operators) / sizeof(fx_operators[0]))
#define BUSTER_FX_FUNCTIONS (BUSTER_FX_OPERATORS * BUSTER_FX_CONTEXTS)

// The function `length` bytes of `name` spell, as its index among the operators' and contexts', or BUSTER_FX_FUNCTIONS.
static unsigned fx_function(const char* name, size_t length)
{
    unsigned found = BUSTER_FX_FUNCTIONS;
    for (unsigned o = 0; o < BUSTER_FX_OPERATORS; o += 1)
    {
        const size_t prefix = strlen(fx_operators[o].name);
        for (unsigned c = 0; prefix < length && c < BUSTER_FX_CONTEXTS; c += 1)
        {
            const bool match = length == prefix + strlen(fx_contexts[c]) && memcmp(name, fx_operators[o].name, prefix) == 0 &&
                               memcmp(name + prefix, fx_contexts[c], length - prefix) == 0;
            found = match ? o * (unsigned)BUSTER_FX_CONTEXTS + c : found;
        }
    }
    return found;
}

// Each function of the subject once, with no quiet comparison where its operator is relational and no signaling one
// where it is an equality (a macro's code has both), and with a comparison of some kind (comis, ucomis, fcomi, fucomi or
// cmpss and cmpsd's).
static bool fx_shape(const char* path)
{
    unsigned seen[BUSTER_FX_FUNCTIONS] = { 0 };
    unsigned quiet[BUSTER_FX_FUNCTIONS] = { 0 };
    unsigned signaling[BUSTER_FX_FUNCTIONS] = { 0 };
    unsigned compares[BUSTER_FX_FUNCTIONS] = { 0 };
    unsigned current = BUSTER_FX_FUNCTIONS;
    FILE* stream = fopen(path, "r");
    bool valid = stream != NULL;
    char line[4096];
    while (valid && fgets(line, sizeof(line), stream) != NULL)
    {
        const char* open = strchr(line, '<');
        const char* close = open != NULL ? strstr(open, ">:") : NULL;
        if (close != NULL)
        {
            current = fx_function(open + 1, (size_t)(close - open - 1));
            if (current < BUSTER_FX_FUNCTIONS)
            {
                seen[current] += 1;
            }
        }
        else if (current < BUSTER_FX_FUNCTIONS)
        {
            unsigned long long address;
            char operation[32];
            if (sscanf(line, " %llx: %31s", &address, operation) == 2)
            {
                const char* bare = operation[0] == 'v' ? operation + 1 : operation;
                const bool is_quiet = strncmp(bare, "ucomis", 6) == 0 || strncmp(operation, "fucomi", 6) == 0;
                const bool is_signaling = strncmp(bare, "comis", 5) == 0 || strncmp(operation, "fcomi", 5) == 0;
                const size_t size = strlen(bare);
                const bool is_mask = strncmp(bare, "cmp", 3) == 0 && size > 5 && (strcmp(bare + size - 2, "ss") == 0 || strcmp(bare + size - 2, "sd") == 0);
                quiet[current] += is_quiet ? 1u : 0u;
                signaling[current] += is_signaling ? 1u : 0u;
                compares[current] += is_quiet || is_signaling || is_mask ? 1u : 0u;
            }
        }
    }
    if (stream != NULL)
    {
        valid = !ferror(stream) && valid;
        valid = fclose(stream) == 0 && valid;
    }
    for (unsigned f = 0; f < BUSTER_FX_FUNCTIONS; f += 1)
    {
        const unsigned kind = fx_operators[f / BUSTER_FX_CONTEXTS].kind;
        const unsigned wrong = kind == 1 ? quiet[f] : kind == 0 ? signaling[f] : 0;
        if (seen[f] != 1 || wrong != 0 || compares[f] == 0)
        {
            fprintf(stderr, "float exceptions shape %s%s: definitions=%u quiet=%u signaling=%u comparisons=%u\n", fx_operators[f / BUSTER_FX_CONTEXTS].name,
                    fx_contexts[f % BUSTER_FX_CONTEXTS], seen[f], quiet[f], signaling[f], compares[f]);
            valid = false;
        }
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
    char directory[] = "/tmp/buster-float-exceptions-XXXXXX";
    const bool created = valid && mkdtemp(directory) != NULL;
    valid = valid && created;
    char subject[128];
    char oracle[128];
    char runner[128];
    char program[128];
    char assembly[128];
    // All paths have a fixed, bounded prefix and fixed suffixes, smaller than their buffers.
    snprintf(subject, sizeof(subject), "%s/subject.o", directory);
    snprintf(oracle, sizeof(oracle), "%s/oracle.o", directory);
    snprintf(runner, sizeof(runner), "%s/main.o", directory);
    snprintf(program, sizeof(program), "%s/program", directory);
    snprintf(assembly, sizeof(assembly), "%s/assembly.txt", directory);
    char source[] = "tests/driver/tier1_float_exceptions.c";
    if (valid)
    {
        // The oracle's functions and the main in units of their own, so that every call the main makes is opaque to it.
        char* functions[] = { argv[2], "-std=c17", "-O2", "-DBUSTER_TIER1_FLOAT_EXCEPTIONS_ORACLE", "-c", source, "-o", oracle, NULL };
        char* main_unit[] = { argv[2], "-std=c17", "-O2", "-DBUSTER_TIER1_FLOAT_EXCEPTIONS_MAIN", "-c", source, "-o", runner, NULL };
        valid = fx_run(functions, NULL) && fx_run(main_unit, NULL);
    }
    static char* const targets[] = { "-march=x86-64", "-march=x86-64-v4" };
    for (unsigned t = 0; valid && t < sizeof(targets) / sizeof(targets[0]); t += 1)
    {
        for (unsigned tier = 0; valid && tier < 2; tier += 1)
        {
            // Fresh outputs: an unsuccessful command must never reuse the preceding target's or tier's files.
            unlink(subject);
            unlink(program);
            unlink(assembly);
            char* compile0[] = { argv[1], "--no-tape", "--lanes", "1", targets[t], "-std=c17", "-DBUSTER_TIER1_FLOAT_EXCEPTIONS_SUBJECT", "-c", source, "-o", subject, NULL };
            char* compile1[] = { argv[1], "--tier1", "--tier1-strict", "--verify", "--lanes", "1", targets[t], "-std=c17", "-DBUSTER_TIER1_FLOAT_EXCEPTIONS_SUBJECT", "-c", source, "-o",
                                subject, NULL };
            char* link[] = { argv[2], runner, oracle, subject, "-lm", "-o", program, NULL };
            char* execute[] = { program, NULL };
            char* disassemble[] = { "objdump", "-d", "--no-show-raw-insn", subject, NULL };
            valid = fx_run(tier == 0 ? compile0 : compile1, NULL) && fx_run(link, NULL) && fx_run(execute, NULL) && fx_run(disassemble, assembly) && fx_shape(assembly);
            printf("Tier %u floating comparisons' exceptions %s: %s\n", tier, targets[t], valid ? "pass" : "FAIL");
        }
    }
    if (valid)
    {
        unlink(subject);
        unlink(oracle);
        unlink(runner);
        unlink(program);
        unlink(assembly);
        valid = rmdir(directory) == 0;
    }
    if (!valid && created)
    {
        fprintf(stderr, "float exceptions regression artifacts retained in %s\n", directory);
    }
    return valid ? 0 : 1;
}

#endif
