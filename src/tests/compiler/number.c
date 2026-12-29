// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Compares the integer code of compiler/number.c with x87, SSE, libgcc and glibc, bit for bit (#6274).
//
//   wf_number_test              all of it, about 5 s
//   wf_number_test --print      also the hash of all results, for number_test_frozen below
//
// Inputs come from a fixed seed: the edges of each format (zeros, both sides of the least normal and least subnormal
// value, the largest one, infinities, NaNs) with each other, then random values. Their significands have long runs of
// equal bits, and the exponents of two operands lie close together, so that ties, cancellations and carries are common.
//
// A host without x87's format has nothing to compare most results with. There they only have to have the hash that this
// host's had: every host computes the same.
//
// A NaN isn't compared with the host's: the rules fix it (docs/c-types-and-constants.md), and x86's own is negative.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <buster/compiler/number.c>

#if defined(__x86_64__) && defined(__GLIBC__) && LDBL_MANT_DIG == 64
#define BUSTER_NUMBER_ORACLE 1
// glibc declares these only where its headers see _Float128, which they don't under clang.
extern __float128 strtof128(const char* restrict text, char** restrict end);
extern int strfromf128(char* restrict out, size_t size, const char* restrict format, __float128 value);
extern __float128 fmaf128(__float128 a, __float128 b, __float128 c);
#else
#define BUSTER_NUMBER_ORACLE 0
#endif

typedef unsigned __int128 NumberBits;

#define BUSTER_NUMBER_FORMATS 4u
#define BUSTER_NUMBER_PAIRS 150000u
#define BUSTER_NUMBER_LITERALS 50000u
#define BUSTER_NUMBER_TIES 1500u
#define BUSTER_NUMBER_COMPLEX 40000u
#define BUSTER_NUMBER_ENVIRONMENT 12000u
#define BUSTER_NUMBER_REPORTS 12u

static const char* const number_names[BUSTER_NUMBER_FORMATS] = { "binary32", "binary64", "x87", "binary128" };

// The results' hash. Any change to it is a change of what the compiler writes: --print shows the new one.
static const uint64_t number_test_frozen = UINT64_C(0xead64618464721df);

typedef struct NumberTest NumberTest;
struct NumberTest
{
    uint64_t random;
    uint64_t hash;
    uint64_t checks;
    uint64_t failures;
};

static NumberTest number_test = { .random = UINT64_C(0x9e3779b97f4a7c15), .hash = UINT64_C(0xcbf29ce484222325) };

static uint64_t number_random(void)
{
    uint64_t x = number_test.random;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    number_test.random = x;
    return x * UINT64_C(0x2545f4914f6cdd1d);
}

static uint32_t number_below(uint32_t limit)
{
    return (uint32_t)((number_random() >> 32) * limit >> 32);
}

static void number_hash(NumberBits bits)
{
    number_test.hash = (number_test.hash ^ (uint64_t)bits) * UINT64_C(0x100000001b3);
    number_test.hash = (number_test.hash ^ (uint64_t)(bits >> 64)) * UINT64_C(0x100000001b3);
    number_test.hash ^= number_test.hash >> 29;
}

static void number_print_bits(const char* name, NumberBits bits)
{
    fprintf(stderr, " %s %016llx%016llx", name, (unsigned long long)(bits >> 64), (unsigned long long)bits);
}

// Counts a result, and reports it if it isn't WANTED.
static void number_check(const char* what, const char* format, NumberBits result, NumberBits wanted, NumberBits a, NumberBits b)
{
    number_hash(result);
    number_test.checks += 1u;
    if (result != wanted)
    {
        number_test.failures += 1u;
        if (number_test.failures <= BUSTER_NUMBER_REPORTS)
        {
            fprintf(stderr, "[number] FAIL: %s, %s:", what, format);
            number_print_bits("of", a);
            number_print_bits("and", b);
            number_print_bits("is", result);
            number_print_bits("and not", wanted);
            fprintf(stderr, "\n");
        }
    }
}

// ---------------------------------------------------------------------------
// Values
// ---------------------------------------------------------------------------

static NumberBits number_compose(uint32_t format, bool negative, uint32_t exponent, NumberBits fraction)
{
    const WfRealLayout layout = wf_real_layouts[format];
    const NumberBits first = (NumberBits)1u << (layout.digits - 1u);
    NumberBits stored = fraction & (first - 1u);
    if (layout.stored == layout.digits && exponent != 0u)
    {
        stored |= first;
    }
    return ((NumberBits)(negative ? 1u : 0u) << layout.exponent_bits | exponent) << layout.stored | stored;
}

static inline uint32_t number_largest(uint32_t format)
{
    return (1u << wf_real_layouts[format].exponent_bits) - 1u;
}

static bool number_is_nan(uint32_t format, NumberBits bits)
{
    const WfRealLayout layout = wf_real_layouts[format];
    const NumberBits fraction = bits & (((NumberBits)1u << (layout.digits - 1u)) - 1u);
    return ((uint32_t)(bits >> layout.stored) & number_largest(format)) == number_largest(format) && fraction != 0u;
}

BUSTER_MAYBE_UNUSED
static bool number_signals(uint32_t format, NumberBits bits)
{
    return number_is_nan(format, bits) && (bits >> (wf_real_layouts[format].digits - 2u) & 1u) == 0u;
}

static NumberBits number_quiet(uint32_t format, NumberBits bits)
{
    return bits | (NumberBits)1u << (wf_real_layouts[format].digits - 2u);
}

static NumberBits number_default_nan(uint32_t format)
{
    return number_quiet(format, number_compose(format, false, number_largest(format), 0u));
}

#define BUSTER_NUMBER_EDGES 34u

// Edge I of FORMAT: 17 magnitudes with both signs.
static NumberBits number_edge(uint32_t format, uint32_t i)
{
    const uint32_t digits = wf_real_layouts[format].digits;
    const uint32_t largest = number_largest(format);
    const uint32_t bias = largest >> 1;
    const NumberBits ones = ~(NumberBits)0u;
    const NumberBits quiet = (NumberBits)1u << (digits - 2u);
    const struct
    {
        uint32_t exponent;
        NumberBits fraction;
    } edges[BUSTER_NUMBER_EDGES / 2u] = {
        { 0u, 0u },
        { 0u, 1u },
        { 0u, 2u },
        { 0u, 3u },
        { 0u, ones },
        { 1u, 0u },
        { 1u, 1u },
        { bias - 1u, ones },
        { bias, 0u },
        { bias, 1u },
        { bias + 1u, quiet },
        { bias + digits, 1u },
        { largest - 1u, 0u },
        { largest - 1u, ones },
        { largest, 0u },
        { largest, quiet | 5u },
        { largest, 9u },
    };
    return number_compose(format, (i & 1u) != 0u, edges[i >> 1].exponent, edges[i >> 1].fraction);
}

// A fraction of few ones, few zeros, or any.
static NumberBits number_fraction(uint32_t digits)
{
    NumberBits fraction = (NumberBits)number_random() << 64 | number_random();
    const uint32_t kind = number_below(8u);
    if (kind < 3u)
    {
        fraction = 0u;
        for (uint32_t i = 0u; i < kind; i += 1u)
        {
            fraction |= (NumberBits)1u << number_below(digits);
        }
    }
    else if (kind < 5u)
    {
        // Ones from one place to another.
        const uint32_t low = number_below(digits);
        fraction = ~(NumberBits)0u << low;
        fraction &= ~(NumberBits)0u >> (127u - (low + number_below(128u - low)));
    }
    return kind == 5u ? ~fraction : fraction;
}

// A random value whose exponent lies near NEAR's, or anywhere if that is 0.
static NumberBits number_value(uint32_t format, uint32_t near)
{
    const uint32_t digits = wf_real_layouts[format].digits;
    const uint32_t largest = number_largest(format);
    NumberBits result;
    if (number_below(64u) == 0u)
    {
        result = number_edge(format, number_below(BUSTER_NUMBER_EDGES));
    }
    else
    {
        uint32_t exponent = number_below(largest);
        const uint32_t kind = number_below(8u);
        if (kind == 0u)
        {
            exponent = number_below(4u);
        }
        else if (near != 0u && kind < 7u)
        {
            const uint32_t moved = near + number_below(kind < 5u ? 6u : 2u * digits + 8u);
            const uint32_t back = kind < 5u ? 3u : digits + 4u;
            exponent = moved < back ? 0u : (moved - back >= largest ? largest - 1u : moved - back);
        }
        result = number_compose(format, number_below(2u) != 0u, exponent, number_fraction(digits));
    }
    return result;
}

static uint32_t number_exponent(uint32_t format, NumberBits bits)
{
    return (uint32_t)(bits >> wf_real_layouts[format].stored) & number_largest(format);
}

// ---------------------------------------------------------------------------
// What the host computes
// ---------------------------------------------------------------------------

#if BUSTER_NUMBER_ORACLE
#define BUSTER_NUMBER_TO(type, name, bytes)     \
    static type name(NumberBits bits)           \
    {                                           \
        type value = 0;                         \
        memcpy(&value, &bits, bytes);           \
        return value;                           \
    }
#define BUSTER_NUMBER_FROM(type, name, bytes)   \
    static NumberBits name(type value)          \
    {                                           \
        NumberBits bits = 0u;                   \
        memcpy(&bits, &value, bytes);           \
        return bits;                            \
    }
BUSTER_NUMBER_TO(float, number_to_f32, 4u)
BUSTER_NUMBER_TO(double, number_to_f64, 8u)
BUSTER_NUMBER_TO(long double, number_to_f80, 10u)
BUSTER_NUMBER_TO(__float128, number_to_f128, 16u)
BUSTER_NUMBER_FROM(float, number_of_f32, 4u)
BUSTER_NUMBER_FROM(double, number_of_f64, 8u)
BUSTER_NUMBER_FROM(long double, number_of_f80, 10u)
BUSTER_NUMBER_FROM(__float128, number_of_f128, 16u)

#define BUSTER_NUMBER_BINARY(type, name, to, of)                                                                            \
    static NumberBits name(uint32_t op, NumberBits x, NumberBits y)                                                         \
    {                                                                                                                       \
        const volatile type a = to(x);                                                                                      \
        const volatile type b = to(y);                                                                                      \
        return of(op == WF_REAL_ADD ? a + b : (op == WF_REAL_SUB ? a - b : (op == WF_REAL_MUL ? a * b : a / b)));           \
    }
BUSTER_NUMBER_BINARY(float, number_binary_f32, number_to_f32, number_of_f32)
BUSTER_NUMBER_BINARY(double, number_binary_f64, number_to_f64, number_of_f64)
BUSTER_NUMBER_BINARY(long double, number_binary_f80, number_to_f80, number_of_f80)
BUSTER_NUMBER_BINARY(__float128, number_binary_f128, number_to_f128, number_of_f128)

static NumberBits number_host_binary(uint32_t format, uint32_t op, NumberBits a, NumberBits b)
{
    NumberBits result;
    switch (format)
    {
        case WF_REAL_F32: result = number_binary_f32(op, a, b); break;
        case WF_REAL_F64: result = number_binary_f64(op, a, b); break;
        case WF_REAL_F80: result = number_binary_f80(op, a, b); break;
        default: result = number_binary_f128(op, a, b); break;
    }
    return result;
}

static NumberBits number_host_fma(uint32_t format, NumberBits a, NumberBits b, NumberBits c)
{
    NumberBits result;
    switch (format)
    {
        case WF_REAL_F32: result = number_of_f32(fmaf(number_to_f32(a), number_to_f32(b), number_to_f32(c))); break;
        case WF_REAL_F64: result = number_of_f64(fma(number_to_f64(a), number_to_f64(b), number_to_f64(c))); break;
        case WF_REAL_F80: result = number_of_f80(fmal(number_to_f80(a), number_to_f80(b), number_to_f80(c))); break;
        default: result = number_of_f128(fmaf128(number_to_f128(a), number_to_f128(b), number_to_f128(c))); break;
    }
    return result;
}

#define BUSTER_NUMBER_ORDER(a, b) ((a) < (b) ? WF_REAL_LESS : ((a) > (b) ? WF_REAL_GREATER : ((a) == (b) ? WF_REAL_EQUAL : WF_REAL_UNORDERED)))

static WfRealOrder number_host_compare(uint32_t format, NumberBits a, NumberBits b)
{
    WfRealOrder result;
    switch (format)
    {
        case WF_REAL_F32: result = BUSTER_NUMBER_ORDER(number_to_f32(a), number_to_f32(b)); break;
        case WF_REAL_F64: result = BUSTER_NUMBER_ORDER(number_to_f64(a), number_to_f64(b)); break;
        case WF_REAL_F80: result = BUSTER_NUMBER_ORDER(number_to_f80(a), number_to_f80(b)); break;
        default: result = BUSTER_NUMBER_ORDER(number_to_f128(a), number_to_f128(b)); break;
    }
    return result;
}

// Through binary128, which holds every value of the others.
static __float128 number_widest(uint32_t format, NumberBits a)
{
    __float128 result;
    switch (format)
    {
        case WF_REAL_F32: result = number_to_f32(a); break;
        case WF_REAL_F64: result = number_to_f64(a); break;
        case WF_REAL_F80: result = number_to_f80(a); break;
        default: result = number_to_f128(a); break;
    }
    return result;
}

static NumberBits number_narrow(uint32_t format, __float128 a)
{
    NumberBits result;
    switch (format)
    {
        case WF_REAL_F32: result = number_of_f32((float)a); break;
        case WF_REAL_F64: result = number_of_f64((double)a); break;
        case WF_REAL_F80: result = number_of_f80((long double)a); break;
        default: result = number_of_f128(a); break;
    }
    return result;
}

static NumberBits number_host_from_int(uint32_t format, __int128 a, bool is_unsigned)
{
    const NumberBits u = (NumberBits)a;
    NumberBits result;
    switch (format)
    {
        case WF_REAL_F32: result = number_of_f32(is_unsigned ? (float)u : (float)a); break;
        case WF_REAL_F64: result = number_of_f64(is_unsigned ? (double)u : (double)a); break;
        case WF_REAL_F80: result = number_of_f80(is_unsigned ? (long double)u : (long double)a); break;
        default: result = number_of_f128(is_unsigned ? (__float128)u : (__float128)a); break;
    }
    return result;
}

static NumberBits number_host_parse(uint32_t format, const char* text, uint32_t* length)
{
    char* end = NULL;
    NumberBits result;
    switch (format)
    {
        case WF_REAL_F32: result = number_of_f32(strtof(text, &end)); break;
        case WF_REAL_F64: result = number_of_f64(strtod(text, &end)); break;
        case WF_REAL_F80: result = number_of_f80(strtold(text, &end)); break;
        default: result = number_of_f128(strtof128(text, &end)); break;
    }
    *length = (uint32_t)(end - text);
    return result;
}
#endif

// ---------------------------------------------------------------------------
// The checks
// ---------------------------------------------------------------------------

static WfReal number_real(uint32_t format, NumberBits bits)
{
    return wf_real_from_bits((WfRealFormat)format, bits);
}

static NumberBits number_bits(uint32_t format, WfReal value)
{
    return wf_real_bits((WfRealFormat)format, value);
}

// The NaN of an operation on A and B, or 0 if none of them is one.
static NumberBits number_passed_nan(uint32_t format, NumberBits a, NumberBits b)
{
    return number_is_nan(format, a) ? number_quiet(format, a) : (number_is_nan(format, b) ? number_quiet(format, b) : 0u);
}

static void number_test_pair(uint32_t format, NumberBits a, NumberBits b)
{
    static const char* const operations[4] = { "a + b", "a - b", "a * b", "a / b" };
    const char* const name = number_names[format];
    const NumberBits passed = number_passed_nan(format, a, b);
    for (uint32_t op = 0u; op < 4u; op += 1u)
    {
        const NumberBits result = number_bits(format, wf_real_binary((WfRealFormat)format, (WfRealOp)op, number_real(format, a), number_real(format, b)));
        NumberBits wanted = result;
#if BUSTER_NUMBER_ORACLE
        wanted = number_host_binary(format, op, a, b);
        wanted = number_is_nan(format, wanted) ? number_default_nan(format) : wanted;
#endif
        number_check(operations[op], name, result, passed != 0u ? passed : wanted, a, b);
    }
    const WfRealOrder order = wf_real_compare((WfRealFormat)format, number_real(format, a), number_real(format, b));
    WfRealOrder wanted_order = order;
#if BUSTER_NUMBER_ORACLE
    wanted_order = number_host_compare(format, a, b);
#endif
    number_check("the order of a and b", name, (NumberBits)order, (NumberBits)wanted_order, a, b);
}

static void number_test_fma(uint32_t format, NumberBits a, NumberBits b, NumberBits c)
{
    const NumberBits result = number_bits(format, wf_real_fma((WfRealFormat)format, number_real(format, a), number_real(format, b), number_real(format, c)));
    NumberBits wanted = result;
#if BUSTER_NUMBER_ORACLE
    wanted = number_host_fma(format, a, b, c);
    if (number_is_nan(format, wanted))
    {
        // As two operations: a NaN product meets c.
        const NumberBits product = number_bits(format, wf_real_binary((WfRealFormat)format, WF_REAL_MUL, number_real(format, a), number_real(format, b)));
        wanted = number_passed_nan(format, product, c);
        wanted = wanted != 0u ? wanted : number_default_nan(format);
    }
#endif
    number_check("a * b + c", number_names[format], result, wanted, a, b);
}

// A as every format, with its sign changed, as integers of six sizes, and as an object has it.
static void number_test_one(uint32_t format, NumberBits a)
{
    const char* const name = number_names[format];
    const WfRealLayout layout = wf_real_layouts[format];
    for (uint32_t to = 0u; to < BUSTER_NUMBER_FORMATS; to += 1u)
    {
        const NumberBits result = number_bits(to, wf_real_convert((WfRealFormat)format, (WfRealFormat)to, number_real(format, a)));
        NumberBits wanted = to == format ? a : result;
#if BUSTER_NUMBER_ORACLE
        // libgcc's conversions keep what fits of a NaN's payload and make it quiet, as the rules have it.
        wanted = to == format ? a : number_narrow(to, number_widest(format, a));
#endif
        number_check("a conversion", number_names[to], result, wanted, a, format);
    }
    number_check("-a", name, number_bits(format, wf_real_negate((WfRealFormat)format, number_real(format, a))),
                 a ^ (NumberBits)1u << (layout.stored + layout.exponent_bits), a, 0u);
    static const uint32_t sizes[4] = { 8u, 32u, 64u, 128u };
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        const uint32_t bits = sizes[i >> 1];
        const bool is_unsigned = (i & 1u) != 0u;
        __int128 value = 0;
        const bool fits = wf_real_to_int((WfRealFormat)format, number_real(format, a), bits, is_unsigned, &value);
        __int128 wanted = value;
        bool wanted_fits = fits;
#if BUSTER_NUMBER_ORACLE
        const __float128 x = number_widest(format, a);
        const __float128 half = (__float128)((NumberBits)1u << (bits - 1u));
        const __float128 above = is_unsigned ? half * 2 : half; // the first value that is too large
        const NumberBits most = ~(NumberBits)0u >> (128u - bits + (is_unsigned ? 0u : 1u));
        const __int128 least = is_unsigned ? 0 : -(__int128)(most >> 1) - (__int128)(most - (most >> 1)) - 1;
        // Below the least value there is room up to the next integer, which binary128 may not hold for 128 bits.
        const bool low = is_unsigned ? x <= -1 : (bits == 128u ? x < -half : x <= -half - 1);
        wanted_fits = x == x && x < above && !low;
        wanted = x != x ? 0 : (low ? least : (x >= above ? (__int128)most : (is_unsigned && x > 0 ? (__int128)(NumberBits)x : (__int128)x)));
#endif
        number_check(is_unsigned ? "an unsigned integer" : "an integer", name, (NumberBits)value, (NumberBits)wanted, a, bits);
        number_check("whether an integer holds a", name, fits ? 1u : 0u, wanted_fits ? 1u : 0u, a, i);
    }
    uint8_t bytes[17];
    memset(bytes, 0xa5, sizeof(bytes));
    wf_real_store((WfRealFormat)format, number_real(format, a), bytes);
    NumberBits stored = 0u;
    const uint32_t size = format == WF_REAL_F32 ? 4u : (format == WF_REAL_F64 ? 8u : 16u);
    memcpy(&stored, bytes, size);
    number_check("an object's bytes", name, stored, a, a, 0u);
    number_check("the byte behind an object", name, bytes[size], 0xa5u, a, 0u);
}

static void number_test_integers(void)
{
    for (uint32_t i = 0u; i < BUSTER_NUMBER_PAIRS; i += 1u)
    {
        const NumberBits value = number_fraction(128u) >> number_below(128u);
        for (uint32_t format = 0u; format < BUSTER_NUMBER_FORMATS; format += 1u)
        {
            for (uint32_t is_unsigned = 0u; is_unsigned < 2u; is_unsigned += 1u)
            {
                const NumberBits result = number_bits(format, wf_real_from_int((WfRealFormat)format, (__int128)value, is_unsigned != 0u));
                NumberBits wanted = result;
#if BUSTER_NUMBER_ORACLE
                wanted = number_host_from_int(format, (__int128)value, is_unsigned != 0u);
#endif
                number_check("from an integer", number_names[format], result, wanted, value, is_unsigned);
            }
        }
    }
}

static void number_test_arithmetic(void)
{
    for (uint32_t format = 0u; format < BUSTER_NUMBER_FORMATS; format += 1u)
    {
        for (uint32_t i = 0u; i < BUSTER_NUMBER_EDGES; i += 1u)
        {
            const NumberBits a = number_edge(format, i);
            number_test_one(format, a);
            for (uint32_t k = 0u; k < BUSTER_NUMBER_EDGES; k += 1u)
            {
                number_test_pair(format, a, number_edge(format, k));
                for (uint32_t m = 0u; m < BUSTER_NUMBER_EDGES; m += 1u)
                {
                    number_test_fma(format, a, number_edge(format, k), number_edge(format, m));
                }
            }
        }
        const uint32_t bias = number_largest(format) >> 1;
        for (uint32_t i = 0u; i < BUSTER_NUMBER_PAIRS; i += 1u)
        {
            // Half of the pairs lie near 1, so that products and quotients stay in range.
            const NumberBits a = number_value(format, number_below(2u) * bias);
            const NumberBits b = number_value(format, number_exponent(format, a));
            number_test_pair(format, a, b);
            number_test_one(format, a);
            // The third operand lies near the product, where digits cancel, or is the product rounded, where nearly all do.
            const NumberBits product = number_bits(format, wf_real_binary((WfRealFormat)format, WF_REAL_MUL, number_real(format, a), number_real(format, b)));
            const NumberBits sign = (NumberBits)1u << (wf_real_layouts[format].stored + wf_real_layouts[format].exponent_bits);
            const NumberBits c = number_below(3u) == 0u ? product ^ sign : number_value(format, number_exponent(format, product));
            number_test_fma(format, a, b, c);
        }
    }
}

// What compiler/number.h has for a value of 80 bits outside a constant.
static void number_test_names(void)
{
    uint64_t low = 0u;
    uint16_t high = 0u;
    wf_ldouble_split(wf_ldouble_join(UINT64_C(0x8123456789abcdef), 0xc123u), &low, &high);
    number_check("a value apart and together", "x87", (NumberBits)high << 64 | low, (NumberBits)0xc123u << 64 | UINT64_C(0x8123456789abcdef), 0u, 0u);
    wf_ldouble_split(wf_f80_neg(wf_f80_from_f64(-1.5)), &low, &high);
    number_check("1.5", "x87", (NumberBits)high << 64 | low, (NumberBits)0x3fffu << 64 | UINT64_C(0xc000000000000000), 0u, 0u);
    const bool right = wf_f80_to_f64(wf_f80_from_f64(0.1)) == 0.1 && !wf_f80_is_nan(wf_f80_from_f64(0.1)) && wf_f80_is_nan(wf_ldouble_join(UINT64_C(0xc000000000000000), 0xffffu));
    number_check("the names", "x87", right ? 1u : 0u, 1u, 0u, 0u);
}

// TEXT in each format, and where it ends.
static void number_test_literal(const char* text)
{
    for (uint32_t format = 0u; format < BUSTER_NUMBER_FORMATS; format += 1u)
    {
        const char* end = NULL;
        const NumberBits result = number_bits(format, wf_real_parse((WfRealFormat)format, text, &end));
        const uint32_t length = (uint32_t)(end - text);
        NumberBits wanted = result;
        uint32_t wanted_length = length;
#if BUSTER_NUMBER_ORACLE
        wanted = number_host_parse(format, text, &wanted_length);
#endif
        const uint64_t failures = number_test.failures;
        number_check("a literal", number_names[format], result, wanted, 0u, 0u);
        number_check("a literal's length", number_names[format], length, wanted_length, 0u, 0u);
        if (number_test.failures != failures && number_test.failures <= BUSTER_NUMBER_REPORTS)
        {
            fprintf(stderr, "[number]   %.200s\n", text);
        }
    }
}

static uint32_t number_put_digits(char* out, uint32_t count, bool hexadecimal)
{
    const uint32_t kind = number_below(6u);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        // Runs of zeros and nines come close to ties, and to the limits of a digit's guess in the division.
        const bool run = kind < 2u && number_below(12u) != 0u;
        const uint32_t digit = run ? (kind == 0u ? 0u : (hexadecimal ? 15u : 9u)) : number_below(hexadecimal ? 16u : 10u);
        out[i] = "0123456789abcdef"[digit];
    }
    return count;
}

static void number_test_random_literals(void)
{
    static char text[5000];
    static const char* const odd[] = {
        "0", "0.0", ".5", "5.", ".", "", "x", "1e", "1e+", "1e-", "1e+x", "1.5e5e5", "1.2.3", "0x", "0x.", "0xg", "0x.g", "0x1", "0x1p", "0x1p+",
        "0x.8", "0x.8p1", "0X1.8P-3f", "0x1.8p3.5", "0x0p99999", "0e99999", "00000000001", "0000.000001e5", "1e99999999999999999999",
        "1e-99999999999999999999", "0x1p99999999999999999999", "0x1p-99999999999999999999", "1.0f", "1.0L", "1.0q", "1.0f128", "1e5000", "1e-5000",
        "3.4028234663852885981170418348451692544e38", "3.4028235677973366163753939545814254e38", "3.40282356779733661637539395458142568448e38",
        "1.797693134862315708145274237317043567980705675258449965989174768031572607800285387605895586327668781715404589535143824642343213268894641827684675467035375169860499105765512820762454900903893289440758685084551339423045832369032229481658085593321233477972e308",
        "1.7976931348623158079372897140530341507993413271003782693617377898044496829276475094664901797758720709633028641669288791094655554785194040263065748867150582068190890200070838367627385484581771153176447573027006985557136695962284291481986083493647529271907416844436551070434271155969950809304288017790417449779e308",
        "1.18973149535723176508575932662800701619646905264169404552969888421216357975531e4932",
        "1.189731495357231765085759326628007130763444687096510237472674821233261358180483686904488595472612039915115437484839309258897667381308687426274524698341565006080871634366004897522143251619531446845952345709482135847036647464830984784714280967845614138476044338404886122905286855313236158695999885790106357018120815363320780964323712757164290613406875202417365323950267880089067517372270610835647545755780793431622213451903817859630690311343850657539360649645193283178291767658965405285113556134369793793281725888015908414675289832538063419234888599898980623114025121674472051872439321323198402942705341366951274739014593816898288994445173400364617928377138074411345791848573595077170437644191743889644885377684738322240608239079061399475675334739784016491742621485229014847672335977897158397334226349734811441653077758264988926030894789604676153104257260141806823027588003441951455327701598071281589597169413965608439504983171255062282026626200048042149808200002060993433681237623857880627479727072877482838438705048034164633337013385405998040701908662387301605018188262573723766279240798931717708807901740265407930976419648877869604017517691938687988088008944251258826969688364194133945780157844364946052713655454906327187428531895100278695119323496808703630436193927592692344820812834297364478686862064169042458555136532055050508189891866846863799917647547291371573500701015197559097453040033031520683518216494195636696077748110598284901343611469214274121810495077979275556645164983850062051066517084647369464036640569339464837172183352956873912042640003611618789278195710052094562761306703551840330110645101995435167626688669627763820604342480357906415212732388090759073005768088698904", // half above binary128's largest
        "4.9406564584124654417656879286822137236505980261432476442558568250067550727020875186529983636163599237979656469544571773092665671035593979639877479601078187812630071319031140452784581716784898210368871863605699873072305000638740915356498438731247339727316961514003171538539807412623856559117102665855668676818703956031062493194527159149245532930545654440112748012970999954193198940908041656332452475714786901472678015935523861155013480352649347201937902681071074917033322268447533357208324319360923829e-324",
        "2.4703282292062327208828439643411068618252990130716238221279284125033775363510437593264991818081799618989828234772285886546332835517796989819938739800539093906315035659515570226392290858392449105184435931802849936536152500319370457678249219365623669863658480757001585769269903706311928279558551332927834338409351978015531246597263579574622766465272827220056374006485499977096599470454020828166226237857393450736339007967761930577506740176324673600968951340535537458516661134223766678604162159680461914e-324",
        "2.4703282292062327208828439643411068618252990130716238221279284125033775363510437593264991818081799618989828234772285886546332835517796989819938739800539093906315035659515570226392290858392449105184435931802849936536152500319370457678249219365623669863658480757001585769269903706311928279558551332927834338409351978015531246597263579574622766465272827220056374006485499977096599470454020828166226237857393450736339007967761930577506740176324673600968951340535537458516661134223766678604162159680461914467e-324",
        "0.5000000298023224f", "1.00000017881393432617187499f", "0x1.000002fffffffffffp0f", "16777217", "9007199254740993", "18446744073709551617", "10384593717069655257060992658440193",
        "0x1.0000000000000800000000000000000000000000000000001p0", "0x1.00000000000008p0", "0x1.00000000000018p0", "0x0.00000000000000000000000000000000000000000000000001p300",
        "0x1.ffffffp127", "0x1.fffffep127", "0x1.fffffefp127", "0x1p-149", "0x1p-150", "0x1.000002p-150", "0x1p-1074", "0x1p-1075", "0x1.0000000000001p-1075", "0x1p-16445", "0x1p-16446", "0x1.8p-16446", "0x1p-16494", "0x1p-16495", "0x1.8p-16495",
        // Integers of more than 128 bits, one above the middle of two values.
        "11417981541647680316116887983825362587765178369", "22835964444424825780686429364690351909196791809",
        "22835963083295358098170515550477302457023070209", "11972621413014756705924586149611791649942903998906369",
        "0x1.fffffffffffffffp16383", "0x1.ffffffffffffffffp16383", "0x1.fffffffffffffffeffffp16383", "0x1.ffffffffffffffffffffffffffff8p16383", "0x1.ffffffffffffffffffffffffffff7fp16383",
    };
    for (uint32_t i = 0u; i < sizeof(odd) / sizeof(odd[0]); i += 1u)
    {
        number_test_literal(odd[i]);
    }
    // The middle of two floats, and a digit above it far behind those that count.
    memset(text, '0', 4400u);
    memcpy(text, "16777217.", 9u);
    text[4400] = '\0';
    number_test_literal(text);
    text[4399] = '1';
    number_test_literal(text);
    // Just above half of the least value, which is 1 in the last place for clang and gcc. glibc 2.39's strtof says 0.
    const char* end = NULL;
    number_check("0x1.000001p-150", number_names[WF_REAL_F32], number_bits(WF_REAL_F32, wf_real_parse(WF_REAL_F32, "0x1.000001p-150", &end)), 1u, 0u, 0u);
    for (uint32_t i = 0u; i < BUSTER_NUMBER_LITERALS; i += 1u)
    {
        const bool hexadecimal = number_below(4u) == 0u;
        const uint32_t size = number_below(64u);
        uint32_t used = 0u;
        if (hexadecimal)
        {
            text[0] = '0';
            text[1] = number_below(2u) == 0u ? 'x' : 'X';
            used = 2u;
        }
        // Mostly the length of written constants, sometimes up to the lexer's longest.
        used += number_put_digits(text + used, number_below(size == 0u ? 2000u : 24u), hexadecimal);
        if (number_below(4u) != 0u)
        {
            text[used] = '.';
            used += 1u;
            used += number_put_digits(text + used, number_below(size == 1u ? 2000u : 28u), hexadecimal);
        }
        const uint32_t exponent = number_below(8u);
        if (exponent != 0u)
        {
            const uint32_t range = exponent < 4u ? 40u : (exponent < 6u ? 340u : (hexadecimal ? 16600u : 5000u));
            used += (uint32_t)snprintf(text + used, 32u, "%c%s%u", hexadecimal ? 'p' : 'e', number_below(2u) == 0u ? "-" : (number_below(2u) == 0u ? "+" : ""),
                                       number_below(range));
        }
        static const char* const suffixes[6] = { "", "f", "L", "q", "e", "." };
        const char* const suffix = suffixes[number_below(6u)];
        memcpy(text + used, suffix, strlen(suffix) + 1u);
        number_test_literal(text);
    }
}

// The decimal digits of the middle between a value and the next one, and of its two neighbours at the last digit. Only
// these need all their digits to be read.
static void number_test_ties(void)
{
#if BUSTER_NUMBER_ORACLE
    enum
    {
        BUSTER_NUMBER_TIE_MAX = 12000,
    };
    static char low[BUSTER_NUMBER_TIE_MAX];
    static char high[BUSTER_NUMBER_TIE_MAX];
    static char text[BUSTER_NUMBER_TIE_MAX + 8];
    for (uint32_t i = 0u; i < BUSTER_NUMBER_TIES; i += 1u)
    {
        const uint32_t format = i % BUSTER_NUMBER_FORMATS;
        const uint32_t digits = wf_real_layouts[format].digits;
        const uint32_t bias = number_largest(format) >> 1;
        // Near 1, or for the two small formats now and then at the least values, whose middles have up to 1,075 digits.
        const bool least = format <= WF_REAL_F64 && number_below(4u) == 0u;
        const uint32_t exponent = least ? number_below(2u) : bias - 60u + number_below(180u);
        const NumberBits a = number_compose(format, false, exponent, number_fraction(digits));
        const NumberBits b = a + 1u;
        const NumberBits next = format == WF_REAL_F80 && (uint64_t)b == 0u ? number_compose(format, false, exponent + 1u, 0u) : b;
        // One digit more than a value's own holds a half of its last place.
        const int32_t place = (int32_t)(exponent == 0u ? 1u : exponent) - (int32_t)bias - (int32_t)digits + 1;
        char spec[16];
        snprintf(spec, sizeof(spec), "%%.%df", place > 0 ? 1 : 1 - place);
        (void)strfromf128(low, sizeof(low), spec, number_widest(format, a));
        const int length = strfromf128(high, sizeof(high), spec, number_widest(format, next));
        int32_t at = length - (int32_t)strlen(low);
        memmove(low + at, low, strlen(low) + 1u);
        memset(low, '0', (size_t)at);
        // (low + high) / 2: the sum from the right, then half of it from the left.
        uint32_t carry = 0u;
        for (at = length - 1; at >= 0; at -= 1)
        {
            if (low[at] != '.')
            {
                const uint32_t sum = (uint32_t)(low[at] - '0') + (uint32_t)(high[at] - '0') + carry;
                low[at] = (char)('0' + sum % 10u);
                carry = sum / 10u;
            }
        }
        for (at = 0; at < length; at += 1)
        {
            text[at] = low[at];
            if (low[at] != '.')
            {
                const uint32_t digit = carry * 10u + (uint32_t)(low[at] - '0');
                text[at] = (char)('0' + digit / 2u);
                carry = digit % 2u;
            }
        }
        text[length] = '\0';
        if (length < 4000)
        {
            number_test_literal(text);
            memcpy(text + length, "0001", 5u);
            number_test_literal(text);
            // One less in the last place: the middle's last digit is 5, unless it is an integer.
            text[length] = '\0';
            at = length - 1;
            while (at > 0 && (text[at] == '0' || text[at] == '.'))
            {
                text[at] = text[at] == '0' ? '9' : '.';
                at -= 1;
            }
            text[at] = (char)(text[at] - 1);
            number_test_literal(text);
        }
    }
#endif
}

static void number_test_spelling(void)
{
    // Values so close below a power of ten that their 21 digits are rounded up to it.
    static const struct
    {
        uint32_t exponent;
        uint64_t significand;
    } nines[5] = {
        { 235u, UINT64_C(9937101110237581153) },
        { 3058u, UINT64_C(15473264498190040908) },
        { 15213u, UINT64_C(0xcd42a11346f34f7d) },
        { 15702u, UINT64_C(0x806bd9714632dff6) },
        { 16791u, UINT64_C(0xc1a12d2fc3978937) },
    };
    for (uint32_t i = 0u; i < BUSTER_NUMBER_LITERALS / 4u; i += 1u)
    {
        // Any exponent takes up to 11,500 digits, so there are fewer of those.
        const uint32_t kind = i < BUSTER_NUMBER_EDGES + 5u || number_below(16u) == 0u ? 0u : 1u + number_below(2u);
        NumberBits a = number_value(WF_REAL_F80, 0u);
        a = i < BUSTER_NUMBER_EDGES ? number_edge(WF_REAL_F80, i) : a;
        if (i >= BUSTER_NUMBER_EDGES && i < BUSTER_NUMBER_EDGES + 5u)
        {
            a = (NumberBits)nines[i - BUSTER_NUMBER_EDGES].exponent << 64 | nines[i - BUSTER_NUMBER_EDGES].significand;
        }
        if (kind == 1u)
        {
            a = number_compose(WF_REAL_F80, false, 16383u - 40u + number_below(140u), number_fraction(64u));
        }
        else if (kind == 2u)
        {
            // Short decimal numbers, as they are written.
            char text[32];
            const char* end = NULL;
            snprintf(text, sizeof(text), "%u.%ue%d", number_below(100u), number_below(1000u), (int)number_below(60u) - 30);
            a = number_bits(WF_REAL_F80, wf_real_parse(WF_REAL_F80, text, &end));
        }
        char out[BUSTER_WF_REAL_SPELL_F80_MAX + 8u];
        char wanted[64];
        memset(out, '~', sizeof(out));
        const uint32_t length = wf_real_spell_f80(number_real(WF_REAL_F80, a).f80, out);
        snprintf(wanted, sizeof(wanted), "%s", out);
#if BUSTER_NUMBER_ORACLE
        snprintf(wanted, sizeof(wanted), "%#.21LgL", number_to_f80(a));
#endif
        const bool same = strcmp(out, wanted) == 0 && length == strlen(out) && length < BUSTER_WF_REAL_SPELL_F80_MAX &&
                          out[BUSTER_WF_REAL_SPELL_F80_MAX] == '~';
        for (uint32_t k = 0u; k < length; k += 8u)
        {
            NumberBits text = 0u;
            memcpy(&text, out + k, length - k < 8u ? length - k : 8u);
            number_hash(text);
        }
        number_check(same ? "a spelling" : out, wanted, same ? 1u : 0u, 1u, a, 0u);
    }
}

// Complex products and quotients against the same formulas on the host's types, each step rounded by the host.
#if BUSTER_NUMBER_ORACLE
#define BUSTER_NUMBER_COMPLEX_HOST(type, stem, format, to, of, inf, copy, scale, log, absolute, largest)                   \
    static type stem##_step(uint32_t op, type x, type y)                                                                   \
    {                                                                                                                      \
        const volatile type a = x;                                                                                         \
        const volatile type b = y;                                                                                         \
        const volatile type r = op == WF_REAL_ADD ? a + b : (op == WF_REAL_SUB ? a - b : (op == WF_REAL_MUL ? a * b : a / b)); \
        return r == r ? r : (a != a ? a + a : (b != b ? b + b : (type)__builtin_nanl("")));                                \
    }                                                                                                                      \
    static type stem##_sum(uint32_t op, type a, type b, type c, type d)                                                    \
    {                                                                                                                      \
        return stem##_step(op, stem##_step(WF_REAL_MUL, a, b), stem##_step(WF_REAL_MUL, c, d));                            \
    }                                                                                                                      \
    static type stem##_box(type a)                                                                                         \
    {                                                                                                                      \
        return copy(isinf(a) ? (type)1 : (type)0, a);                                                                      \
    }                                                                                                                      \
    static type stem##_drop(type a)                                                                                        \
    {                                                                                                                      \
        return a != a ? copy((type)0, a) : a;                                                                              \
    }                                                                                                                      \
    static void stem##_complex(bool divides, const NumberBits in[4], NumberBits out[2])                                    \
    {                                                                                                                      \
        type a = to(in[0]);                                                                                                \
        type b = to(in[1]);                                                                                                \
        type c = to(in[2]);                                                                                                \
        type d = to(in[3]);                                                                                                \
        type re;                                                                                                           \
        type im;                                                                                                           \
        if (divides)                                                                                                       \
        {                                                                                                                  \
            const bool signals = number_signals(format, in[2]) || number_signals(format, in[3]);                           \
            const type most = signals ? (type)__builtin_nanl("") : largest(absolute(c), absolute(d));                      \
            const int power = isfinite(most) && most != 0 ? (int)log(most) : 0;                                            \
            c = scale(c, -power);                                                                                          \
            d = scale(d, -power);                                                                                          \
            const type under = stem##_sum(WF_REAL_ADD, c, c, d, d);                                                        \
            re = scale(stem##_step(WF_REAL_DIV, stem##_sum(WF_REAL_ADD, a, c, b, d), under), -power);                      \
            im = scale(stem##_step(WF_REAL_DIV, stem##_sum(WF_REAL_SUB, b, c, a, d), under), -power);                      \
            if (re != re && im != im)                                                                                      \
            {                                                                                                              \
                if (under == 0 && (a == a || b == b))                                                                      \
                {                                                                                                          \
                    re = stem##_step(WF_REAL_MUL, copy(inf, c), a);                                                        \
                    im = stem##_step(WF_REAL_MUL, copy(inf, c), b);                                                        \
                }                                                                                                          \
                else if ((isinf(a) || isinf(b)) && isfinite(c) && isfinite(d))                                             \
                {                                                                                                          \
                    a = stem##_box(a);                                                                                     \
                    b = stem##_box(b);                                                                                     \
                    re = stem##_step(WF_REAL_MUL, inf, stem##_sum(WF_REAL_ADD, a, c, b, d));                               \
                    im = stem##_step(WF_REAL_MUL, inf, stem##_sum(WF_REAL_SUB, b, c, a, d));                               \
                }                                                                                                          \
                else if (isinf(most) && isfinite(a) && isfinite(b))                                                        \
                {                                                                                                          \
                    c = stem##_box(c);                                                                                     \
                    d = stem##_box(d);                                                                                     \
                    re = stem##_step(WF_REAL_MUL, 0, stem##_sum(WF_REAL_ADD, a, c, b, d));                                 \
                    im = stem##_step(WF_REAL_MUL, 0, stem##_sum(WF_REAL_SUB, b, c, a, d));                                 \
                }                                                                                                          \
            }                                                                                                              \
        }                                                                                                                  \
        else                                                                                                               \
        {                                                                                                                  \
            const type ac = stem##_step(WF_REAL_MUL, a, c);                                                                \
            const type bd = stem##_step(WF_REAL_MUL, b, d);                                                                \
            const type ad = stem##_step(WF_REAL_MUL, a, d);                                                                \
            const type bc = stem##_step(WF_REAL_MUL, b, c);                                                                \
            re = stem##_step(WF_REAL_SUB, ac, bd);                                                                         \
            im = stem##_step(WF_REAL_ADD, ad, bc);                                                                         \
            if (re != re && im != im)                                                                                      \
            {                                                                                                              \
                bool again = false;                                                                                        \
                if (isinf(a) || isinf(b))                                                                                  \
                {                                                                                                          \
                    a = stem##_box(a);                                                                                     \
                    b = stem##_box(b);                                                                                     \
                    c = stem##_drop(c);                                                                                    \
                    d = stem##_drop(d);                                                                                    \
                    again = true;                                                                                          \
                }                                                                                                          \
                if (isinf(c) || isinf(d))                                                                                  \
                {                                                                                                          \
                    c = stem##_box(c);                                                                                     \
                    d = stem##_box(d);                                                                                     \
                    a = stem##_drop(a);                                                                                    \
                    b = stem##_drop(b);                                                                                    \
                    again = true;                                                                                          \
                }                                                                                                          \
                if (!again && (isinf(ac) || isinf(bd) || isinf(ad) || isinf(bc)))                                          \
                {                                                                                                          \
                    a = stem##_drop(a);                                                                                    \
                    b = stem##_drop(b);                                                                                    \
                    c = stem##_drop(c);                                                                                    \
                    d = stem##_drop(d);                                                                                    \
                    again = true;                                                                                          \
                }                                                                                                          \
                if (again)                                                                                                 \
                {                                                                                                          \
                    re = stem##_step(WF_REAL_MUL, inf, stem##_sum(WF_REAL_SUB, a, c, b, d));                               \
                    im = stem##_step(WF_REAL_MUL, inf, stem##_sum(WF_REAL_ADD, a, d, b, c));                               \
                }                                                                                                          \
            }                                                                                                              \
        }                                                                                                                  \
        out[0] = of(re);                                                                                                   \
        out[1] = of(im);                                                                                                   \
    }
BUSTER_NUMBER_COMPLEX_HOST(float, number_f32, WF_REAL_F32, number_to_f32, number_of_f32, HUGE_VALF, copysignf, scalbnf, ilogbf, fabsf, fmaxf)
BUSTER_NUMBER_COMPLEX_HOST(double, number_f64, WF_REAL_F64, number_to_f64, number_of_f64, HUGE_VAL, copysign, scalbn, ilogb, fabs, fmax)
BUSTER_NUMBER_COMPLEX_HOST(long double, number_f80, WF_REAL_F80, number_to_f80, number_of_f80, HUGE_VALL, copysignl, scalbnl, ilogbl, fabsl, fmaxl)
#endif

static void number_test_complex_pair(uint32_t format, const NumberBits in[4])
{
    const WfReal a[2] = { number_real(format, in[0]), number_real(format, in[1]) };
    const WfReal b[2] = { number_real(format, in[2]), number_real(format, in[3]) };
    for (uint32_t divides = 0u; divides < 2u; divides += 1u)
    {
        WfReal result[2];
        if (divides != 0u)
        {
            wf_real_complex_div((WfRealFormat)format, a, b, result);
        }
        else
        {
            wf_real_complex_mul((WfRealFormat)format, a, b, result);
        }
        const NumberBits bits[2] = { number_bits(format, result[0]), number_bits(format, result[1]) };
        NumberBits wanted[2] = { bits[0], bits[1] };
#if BUSTER_NUMBER_ORACLE
        if (format == WF_REAL_F32)
        {
            number_f32_complex(divides != 0u, in, wanted);
        }
        else if (format == WF_REAL_F64)
        {
            number_f64_complex(divides != 0u, in, wanted);
        }
        else
        {
            number_f80_complex(divides != 0u, in, wanted);
        }
#endif
        const char* const names[2][2] = { { "a complex product's real part", "a complex product's imaginary part" },
                                          { "a complex quotient's real part", "a complex quotient's imaginary part" } };
        for (uint32_t part = 0u; part < 2u; part += 1u)
        {
            number_check(names[divides][part], number_names[format], bits[part], wanted[part], in[0], in[2]);
        }
    }
}

static void number_test_complex(void)
{
    for (uint32_t format = WF_REAL_F32; format <= WF_REAL_F80; format += 1u)
    {
        for (uint32_t i = 0u; i < BUSTER_NUMBER_EDGES * BUSTER_NUMBER_EDGES * BUSTER_NUMBER_EDGES; i += 1u)
        {
            const NumberBits in[4] = {
                number_edge(format, i % BUSTER_NUMBER_EDGES),
                number_edge(format, i / BUSTER_NUMBER_EDGES % BUSTER_NUMBER_EDGES),
                number_edge(format, i / BUSTER_NUMBER_EDGES / BUSTER_NUMBER_EDGES),
                number_edge(format, number_below(BUSTER_NUMBER_EDGES)),
            };
            number_test_complex_pair(format, in);
        }
        const uint32_t bias = number_largest(format) >> 1;
        for (uint32_t i = 0u; i < BUSTER_NUMBER_COMPLEX; i += 1u)
        {
            const uint32_t near = number_below(3u) == 0u ? number_below(number_largest(format)) : bias;
            const NumberBits in[4] = { number_value(format, near), number_value(format, near), number_value(format, near), number_value(format, near) };
            number_test_complex_pair(format, in);
        }
    }
}

// Every function of the integer code on inputs from SEED: the hash of what they give.
static uint64_t number_environment_hash(uint64_t seed)
{
    static const WfRealOp ops[4] = { WF_REAL_ADD, WF_REAL_SUB, WF_REAL_MUL, WF_REAL_DIV };
    const NumberTest before = number_test;
    char text[64 + BUSTER_WF_REAL_SPELL_F80_MAX];
    number_test.random = seed;
    number_test.hash = seed;
    for (uint32_t i = 0u; i < BUSTER_NUMBER_ENVIRONMENT; i += 1u)
    {
        const uint32_t format = i % BUSTER_NUMBER_FORMATS;
        const uint32_t bias = number_largest(format) >> 1;
        const NumberBits a = i % 8u < 4u ? number_value(format, bias) : number_edge(format, number_below(BUSTER_NUMBER_EDGES));
        const NumberBits b = number_value(format, number_exponent(format, a));
        const WfReal x = number_real(format, a);
        const WfReal y = number_real(format, b);
        const WfReal z[2] = { number_real(format, number_value(format, bias)), y };
        const WfReal w[2] = { y, x };
        for (uint32_t op = 0u; op < 4u; op += 1u)
        {
            number_hash(number_bits(format, wf_real_binary((WfRealFormat)format, ops[op], x, y)));
        }
        number_hash(number_bits(format, wf_real_fma((WfRealFormat)format, x, y, z[0])));
        number_hash((NumberBits)wf_real_compare((WfRealFormat)format, x, y));
        for (uint32_t to = 0u; to < BUSTER_NUMBER_FORMATS; to += 1u)
        {
            number_hash(number_bits(to, wf_real_convert((WfRealFormat)format, (WfRealFormat)to, x)));
        }
        number_hash(number_bits(format, wf_real_from_int((WfRealFormat)format, (__int128)number_fraction(128u), (i & 16u) != 0u)));
        __int128 integer = 0;
        number_hash((NumberBits)wf_real_to_int((WfRealFormat)format, x, 64u, false, &integer));
        number_hash((NumberBits)integer);
        if (format != WF_REAL_F128)
        {
            WfReal parts[2];
            wf_real_complex_mul((WfRealFormat)format, z, w, parts);
            number_hash(number_bits(format, parts[0]));
            number_hash(number_bits(format, parts[1]));
            wf_real_complex_div((WfRealFormat)format, z, w, parts);
            number_hash(number_bits(format, parts[0]));
            number_hash(number_bits(format, parts[1]));
        }
        uint32_t used = number_put_digits(text, 1u + number_below(24u), false);
        text[used] = '.';
        used += 1u + number_put_digits(text + used + 1u, number_below(24u), false);
        snprintf(text + used, 16u, "e%d", (int)number_below(80u) - 40);
        const char* end = NULL;
        number_hash(number_bits(format, wf_real_parse((WfRealFormat)format, text, &end)));
        number_hash((NumberBits)(end - text));
        if (i % 128u == 2u || i % 512u == 6u) // of the format; an edge's thousands of digits take a millisecond
        {
            const uint32_t length = wf_real_spell_f80(x.f80, text);
            for (uint32_t k = 0u; k < length; k += 1u)
            {
                number_hash((NumberBits)(uint8_t)text[k]);
            }
        }
    }
    const uint64_t hash = number_test.hash;
    number_test = before;
    return hash;
}

// The integer code doesn't read the floating-point environment: it gives the same results in each other rounding mode, and
// on x86-64 also with subnormal values taken as 0 (FTZ and DAZ) and with x87 rounding to 53 bits. Each environment first
// has to show in the host's own arithmetic, or the comparison would prove nothing.
static void number_test_environment(void)
{
    static const struct
    {
        const char* name;
        int rounding;
        bool flushes;
        bool narrow;
    } environments[] = {
        { "rounding upward", FE_UPWARD, false, false },
        { "rounding downward", FE_DOWNWARD, false, false },
        { "rounding toward zero", FE_TOWARDZERO, false, false },
#if defined(__x86_64__)
        { "FTZ and DAZ", FE_TONEAREST, true, false },
        { "x87 with 53 bits", FE_TONEAREST, false, true },
#endif
    };
    // Through a pointer that the compiler can't see through, so that no call is moved over a change of the environment.
    uint64_t (*volatile hash)(uint64_t) = number_environment_hash;
    volatile double one = 1.0;
    volatile double three = 3.0;
    volatile double ten = 10.0;
    volatile double least_normal = DBL_MIN;
    volatile long double wide = 1.0L;
    const uint64_t seed = UINT64_C(0x6a09e667f3bcc909);
    const uint64_t wanted = hash(seed);
    const double third = one / three;
    const double tenth = one / ten;
    const long double wide_third = wide / (long double)three;
    for (uint32_t i = 0u; i < sizeof(environments) / sizeof(environments[0]); i += 1u)
    {
        fenv_t saved;
        bool ok = fegetenv(&saved) == 0 && fesetround(environments[i].rounding) == 0;
#if defined(__x86_64__)
        if (environments[i].flushes)
        {
            __builtin_ia32_ldmxcsr(__builtin_ia32_stmxcsr() | 0x8040u);
        }
        if (environments[i].narrow)
        {
            uint16_t control = 0u;
            __asm__ volatile("fnstcw %0" : "=m"(control));
            control = (uint16_t)((control & ~0x300u) | 0x200u);
            __asm__ volatile("fldcw %0" : : "m"(control));
        }
#endif
        volatile double host_third = one / three;
        volatile double host_tenth = one / ten;
        volatile double host_half = least_normal / ten;
        volatile long double host_wide = wide / (long double)three;
        const uint64_t got = hash(seed);
        ok = fesetenv(&saved) == 0 && ok;
        const bool shows = environments[i].flushes ? host_half == 0.0
                                                   : (environments[i].narrow ? host_wide != wide_third : host_third != third || host_tenth != tenth);
        if (!ok || !shows)
        {
            fprintf(stderr, "[number] FAIL: the host's arithmetic doesn't show %s\n", environments[i].name);
            number_test.failures += 1u;
        }
        number_check(environments[i].name, "the integer code", got, wanted, 0u, 0u);
    }
}

// Binary16 (WF_REAL_F16, #6814): exhaustive 65,536-value conversion checks, edge arithmetic and comparisons,
// exact round-to-nearest-even ties (including double-rounding traps) and decimal/hex parsing.
static void number_test_f16(void)
{
    for (uint32_t raw = 0u; raw < 65536u; raw += 1u)
    {
        const WfReal h = { .f16 = (uint16_t)raw };
        const bool nan = (raw & 0x7fffu) > 0x7c00u;
        const WfReal f32 = wf_real_convert(WF_REAL_F16, WF_REAL_F32, h);
        const WfReal f64 = wf_real_convert(WF_REAL_F16, WF_REAL_F64, h);
        const WfReal f80 = wf_real_convert(WF_REAL_F16, WF_REAL_F80, h);
        const WfReal f128 = wf_real_convert(WF_REAL_F16, WF_REAL_F128, h);
        const WfReal back32 = wf_real_convert(WF_REAL_F32, WF_REAL_F16, f32);
        const WfReal back64 = wf_real_convert(WF_REAL_F64, WF_REAL_F16, f64);
        const WfReal back80 = wf_real_convert(WF_REAL_F80, WF_REAL_F16, f80);
        const WfReal back128 = wf_real_convert(WF_REAL_F128, WF_REAL_F16, f128);
        if (!nan)
        {
            number_check("f16->f32->f16", "binary16", back32.f16, raw, raw, 0u);
            number_check("f16->f64->f16", "binary16", back64.f16, raw, raw, 0u);
            number_check("f16->f80->f16", "binary16", back80.f16, raw, raw, 0u);
            number_check("f16->f128->f16", "binary16", back128.f16, raw, raw, 0u);
        }
        else
        {
            number_check("f16 nan roundtrip", "binary16", (back32.f16 & 0x7fffu) > 0x7c00u ? 1u : 0u, 1u, raw, 0u);
        }
#if BUSTER_NUMBER_ORACLE
        _Float16 hv = 0;
        const uint16_t bits16 = (uint16_t)raw;
        memcpy(&hv, &bits16, 2u);
        if (!nan)
        {
            const float host_f = (float)hv;
            const double host_d = (double)hv;
            number_check("f16->f32 oracle", "binary16", number_of_f32(f32.f32), number_of_f32(host_f), raw, 0u);
            number_check("f16->f64 oracle", "binary16", number_of_f64(f64.f64), number_of_f64(host_d), raw, 0u);
        }
#endif
    }

    // Double-rounding traps from double (0x1.002p0 is the exact midpoint between 0x3c00 and 0x3c01).
    static const struct
    {
        double input;
        uint16_t want;
    } traps[] = {
        { 0.0, 0x0000u },
        { -0.0, 0x8000u },
        { 0x1.0020000000000p0, 0x3c00u },
        { 0x1.0020000000001p0, 0x3c01u },
        { 0x1.0060000000000p0, 0x3c02u },
        { 0x1p-25, 0x0000u },
        { 0x1.0000000000001p-25, 0x0001u },
        { 0x1.8p-24, 0x0002u },
        { 0x1p-14 - 0x1p-25, 0x0400u },
        { 65519.99999999999, 0x7bffu },
        { 65520.0, 0x7c00u },
        { -65520.0, 0xfc00u },
    };
    for (uint32_t i = 0u; i < sizeof(traps) / sizeof(traps[0]); i += 1u)
    {
        const WfReal got = wf_real_convert(WF_REAL_F64, WF_REAL_F16, (WfReal){ .f64 = traps[i].input });
        number_check("f64->f16 trap", "binary16", got.f16, traps[i].want, i, 0u);
    }

    // Integer ties -> binary16.
    static const struct
    {
        int64_t input;
        uint16_t want;
    } int_ties[] = {
        { 0, 0x0000u },
        { 1, 0x3c00u },
        { -1, 0xbc00u },
        { 2048, 0x6800u },
        { 2049, 0x6800u },
        { 2050, 0x6801u },
        { 2051, 0x6802u },
        { 65504, 0x7bffu },
        { 65519, 0x7bffu },
        { 65520, 0x7c00u },
        { -65519, 0xfbffu },
        { -65520, 0xfc00u },
    };
    for (uint32_t i = 0u; i < sizeof(int_ties) / sizeof(int_ties[0]); i += 1u)
    {
        const WfReal got = wf_real_from_int(WF_REAL_F16, (__int128)int_ties[i].input, false);
        number_check("i64->f16 tie", "binary16", got.f16, int_ties[i].want, (uint64_t)int_ties[i].input, 0u);
    }

    // Decimal and hexadecimal parsing into binary16.
    static const struct
    {
        const char* text;
        uint16_t want;
    } literals[] = {
        { "0.0", 0x0000u },
        { "1.5", 0x3e00u },
        { "0.1", 0x2e66u },
        { "65504.0", 0x7bffu },
        { "65519.9999", 0x7bffu },
        { "65520.0", 0x7c00u },
        { "6.103515625e-5", 0x0400u },
        { "9.765625e-4", 0x1400u },
        { "5.9604644775390625e-8", 0x0001u },
        { "2.98023223876953125e-8", 0x0000u },
        { "2.9802322387695313e-8", 0x0001u },
        { "0x1.8p0", 0x3e00u },
        { "0x1.ffcp+15", 0x7bffu },
        { "0x1p-24", 0x0001u },
        { "0x1p-25", 0x0000u },
        { "0x1.0001p-25", 0x0001u },
    };
    for (uint32_t i = 0u; i < sizeof(literals) / sizeof(literals[0]); i += 1u)
    {
        const char* end = NULL;
        const WfReal got = wf_real_parse(WF_REAL_F16, literals[i].text, &end);
        number_check("parse f16", "binary16", got.f16, literals[i].want, i, 0u);
        number_check("parse f16 end", "binary16", (uint64_t)(end - literals[i].text), strlen(literals[i].text), i, 0u);
    }

    // Edge-pair binary arithmetic and comparisons compared with exact binary64 single-op rounding.
    for (uint32_t i = 0u; i < BUSTER_NUMBER_EDGES; i += 1u)
    {
        const uint16_t a = (uint16_t)number_edge(WF_REAL_F16, i);
        const WfReal ra = { .f16 = a };
        const double da = wf_real_convert(WF_REAL_F16, WF_REAL_F64, ra).f64;
        for (uint32_t j = 0u; j < BUSTER_NUMBER_EDGES; j += 1u)
        {
            const uint16_t b = (uint16_t)number_edge(WF_REAL_F16, j);
            const WfReal rb = { .f16 = b };
            const double db = wf_real_convert(WF_REAL_F16, WF_REAL_F64, rb).f64;
            const WfRealOrder want_ord = BUSTER_NUMBER_ORDER(da, db);
            number_check("f16 cmp", "binary16", (NumberBits)wf_real_compare(WF_REAL_F16, ra, rb), (NumberBits)want_ord, a, b);
            for (uint32_t op = WF_REAL_ADD; op <= WF_REAL_DIV; op += 1u)
            {
                const WfReal got = wf_real_binary(WF_REAL_F16, (WfRealOp)op, ra, rb);
                const double dv = op == WF_REAL_ADD ? da + db : (op == WF_REAL_SUB ? da - db : (op == WF_REAL_MUL ? da * db : da / db));
                const WfReal want = wf_real_convert(WF_REAL_F64, WF_REAL_F16, (WfReal){ .f64 = dv });
                if ((want.f16 & 0x7fffu) > 0x7c00u)
                {
                    number_check("f16 bin nan", "binary16", (got.f16 & 0x7fffu) > 0x7c00u ? 1u : 0u, 1u, a, b);
                }
                else
                {
                    number_check("f16 bin", "binary16", got.f16, want.f16, a, b);
                }
            }
        }
    }
}

int main(int argc, char** argv)
{
    const bool print = argc == 2 && strcmp(argv[1], "--print") == 0;
    int status = 0;
    if (argc > 2 || (argc == 2 && !print))
    {
        fprintf(stderr, "usage: wf_number_test [--print]\n");
        status = 2;
    }
    else
    {
        number_test_arithmetic();
        number_test_integers();
        number_test_random_literals();
        number_test_spelling();
        number_test_complex();
        // Every host has run the same checks up to here, and has the same hash.
        const uint64_t hash = number_test.hash;
        number_test_names();
        number_test_ties();
        number_test_f16();
        number_test_environment();
        if (print)
        {
            printf("0x%016llx\n", (unsigned long long)hash);
        }
        if (hash != number_test_frozen)
        {
            fprintf(stderr, "[number] FAIL: the results' hash is 0x%016llx and not 0x%016llx\n", (unsigned long long)hash,
                    (unsigned long long)number_test_frozen);
            number_test.failures += 1u;
        }
        printf("[number] %llu results, %s; %llu failures\n", (unsigned long long)number_test.checks,
               BUSTER_NUMBER_ORACLE != 0 ? "each compared with this host's" : "compared by their hash alone",
               (unsigned long long)number_test.failures);
        status = number_test.failures != 0u ? 1 : 0;
    }
    return status;
}
