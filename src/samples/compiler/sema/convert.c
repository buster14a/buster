// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The rest of each program of wf_sema's matrices `convert` and `into` (src/tests/compiler/sema_cells.c). It holds the
// operands, takes the values and runs the unit's functions, for ten values each. Its line has a checksum for each source
// over all destinations, and one for each destination over all sources: `b:3f1c09a2 c:... / b:7c2...`. So a wrong pair
// shows in both halves. With an argument it prints every value instead, to compare two compilers' programs:
//   wf_sema --unit convert '-g_##s' argument > unit.c
//   CC -Itests/wavefront/sema -c unit.c && clang -no-pie unit.o src/samples/compiler/sema/convert.c -latomic && ./a.out all
//
// A function isn't called with a value for which C leaves it undefined (defined()), and the operands of arithmetic are
// small enough for its result. wf_sema --refresh runs the programs with -fsanitize=undefined to check that.
#include "convert.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define SETS 10

typedef struct Type Type;
struct Type
{
    const char* name;
    int bits; // 0: a floating type
    int is_signed;
};

static const Type types[] = {
    { "b", 1, 0 }, { "c", 8, 1 }, { "sc", 8, 1 }, { "uc", 8, 0 }, { "s", 16, 1 }, { "us", 16, 0 }, { "i", 32, 1 }, { "u", 32, 0 },
    { "l", 64, 1 }, { "ul", 64, 0 }, { "x", 128, 1 }, { "ux", 128, 0 }, { "f", 0, 1 }, { "d", 0, 1 }, { "ld", 0, 1 },
    { "b3u", b3u_w, 0 }, { "b5s", b5s_w, 1 }, { "b1b", b1b_w, 0 }, { "b8uc", b8uc_w, 0 }, { "b40ul", b40ul_w, 0 }, { "b33l", b33l_w, 1 }, { "b32u", b32u_w, 0 },
};

// ---------------------------------------------------------------------------------------------------------------
// The operands.

#define OBJECTS(d)                                        \
    d##_t g_##d, h_##d, t_##d;                            \
    static d##_t p_target_##d, q_target_##d;              \
    d##_t *p_##d = &p_target_##d, *q_##d = &q_target_##d; \
    _Atomic d##_t ga_##d, ta_##d;
TYPES(OBJECTS)
struct Fields gb, tb;
int one = 1;
static signed char all_bytes[601];
static long all_longs[601];
static struct Three all_threes[601];
signed char* bytes = all_bytes + 300;
long* longs = all_longs + 300;
struct Three* threes = all_threes + 300;
struct Members gm;

// The k-th value of an integer of so many bits:
//   0  a small one                      5  the largest signed one
//   1  the largest, or -1               6  the top bit of every byte, so that every narrower type has a negative one
//   2  the least, or the top bit        7  just above the middle between two floats or doubles: rounding twice gets it wrong
//   3  0                                8  the largest unsigned char
//   4  one whose bytes all differ       9  -129, whose low byte is positive
// Sums and products of int, long and __int128 have to fit, so they get the values of half as many bits, and so does an
// unsigned short, whose products are an int's. DOUBLES are shifted left.
static ux_t integer_value(int bits, int is_signed, int values, int k)
{
    const int half = (values == SUMS && is_signed && bits >= 32) || (values == PRODUCTS && ((is_signed && bits >= 32) || bits == 16));
    const int width = half ? bits / 2 : bits;
    const ux_t all = (ux_t)-1;
    const ux_t top = (ux_t)1 << (width - 1);
    const ux_t large = is_signed ? top >> 1 : top;
    ux_t value = 0;
    switch (k)
    {
        case 0: value = 5; break;
        case 1: value = all; break;
        case 2: value = is_signed ? -top : top; break;
        case 3: break;
        case 4: value = ((ux_t)0x0123456789ABCDEFu << 64) | 0x1122334455667789u; break;
        case 5: value = top - 1; break;
        case 6: value = all / 255 * 128; break;
        // A float has 24 bits, a double 53. An unsigned long is halved before a cvtsi2sd, and a signed one must not pass through a double.
        case 7: value = width < 32 ? 1 : large + (large >> (width == 128 || (width == 64 && !is_signed) ? 53 : 24)) + 1; break;
        case 8: value = 255; break;
        case 9: value = all - 128; break;
    }
    if (half && k != 1 && k != 2 && k != 9)
    {
        value &= 2 * top - 1;
    }
    if (values == DOUBLES && is_signed)
    {
        value &= (((ux_t)1 << (bits - 1)) - 1) >> 1;
    }
    return value;
}

// The k-th value of a floating type. 5 and 8 are beyond 2^31, 2^63 or 2^64, 6 isn't a number, 7 is just above the middle
// between two floats, and 9 is a 0, whose negative has a sign. TRUNCATES are cast to every type in the row itself.
static long double floating_value(const char* name, int values, int k)
{
    static const long double any[SETS] = { 5.5, -1.25, 200.75, 0.25, 65.0, 0, __builtin_nan(""), 0, 0, 0 };
    static const long double fit[SETS] = { 5.5, -0.5, 100.75, 0.25, 65.0, 126.5, 0, 1.5, 127, 3 };
    static const long double own[3][3] = {
        { 3e9L, 0x1.000002p0L, -3e9L },
        { 1e19L, 0x1.0000010000004p0L, 3e19L },
        { 3e19L, 0x1.00000100000001p0L, 1e19L + 1 },
    };
    const long double* const special = own[strcmp(name, "f") == 0 ? 0 : strcmp(name, "d") == 0 ? 1 : 2];
    return values == TRUNCATES ? fit[k] : k == 5 ? special[0] : k == 7 ? special[1] : k == 8 ? special[2] : any[k];
}

#define INTEGER_OPERANDS(d, bits, is_signed)                       \
    g_##d = (d##_t)integer_value(bits, is_signed, unit.values, k); \
    t_##d = (d##_t)integer_value(bits, is_signed, unit.values, (k + 1) % SETS);
#define FLOATING_OPERANDS(d)                           \
    g_##d = (d##_t)floating_value(#d, unit.values, k); \
    t_##d = (d##_t)floating_value(#d, unit.values, (k + 1) % SETS);
#define COPIES(d)         \
    h_##d = 3;            \
    gm.m_##d = g_##d;     \
    p_target_##d = g_##d; \
    q_target_##d = 0;     \
    ga_##d = g_##d;       \
    ta_##d = t_##d;
#define FIELD_OPERANDS(d, is_signed)                               \
    gb.d = (d##_t)integer_value(d##_w, is_signed, unit.values, k); \
    tb.d = (d##_t)integer_value(d##_w, is_signed, unit.values, (k + 1) % SETS);

static void set(int k)
{
    INTEGER_OPERANDS(b, 1, 0)
    INTEGER_OPERANDS(c, 8, 1)
    INTEGER_OPERANDS(sc, 8, 1)
    INTEGER_OPERANDS(uc, 8, 0)
    INTEGER_OPERANDS(s, 16, 1)
    INTEGER_OPERANDS(us, 16, 0)
    INTEGER_OPERANDS(i, 32, 1)
    INTEGER_OPERANDS(u, 32, 0)
    INTEGER_OPERANDS(l, 64, 1)
    INTEGER_OPERANDS(ul, 64, 0)
    INTEGER_OPERANDS(x, 128, 1)
    INTEGER_OPERANDS(ux, 128, 0)
    FLOATING_OPERANDS(f)
    FLOATING_OPERANDS(d)
    FLOATING_OPERANDS(ld)
    TYPES(COPIES)
    memset(&gb, 0, sizeof(gb));
    memset(&tb, 0, sizeof(tb));
    FIELD_OPERANDS(b3u, 0)
    FIELD_OPERANDS(b5s, 1)
    FIELD_OPERANDS(b1b, 0)
    FIELD_OPERANDS(b8uc, 0)
    FIELD_OPERANDS(b40ul, 0)
    FIELD_OPERANDS(b33l, 1)
    FIELD_OPERANDS(b32u, 0)
}

// ---------------------------------------------------------------------------------------------------------------
// What a function observed.

static unsigned observed; // FNV-1a
static int prints;

void O(const void* p, unsigned long n)
{
    for (unsigned long i = 0; i < n; i += 1)
    {
        const unsigned char byte = ((const unsigned char*)p)[i];
        observed = (observed ^ byte) * 0x01000193u;
        if (prints)
        {
            printf("%02x", byte);
        }
    }
    if (prints)
    {
        printf(" ");
    }
}

// A third in the type of a result. It isn't a number if the result wasn't finite, and then says nothing about the type. So each of a
// function's operations has to have a finite result for one of the operands' values, or the program ends with 3.
static unsigned thirds;
static unsigned finite;

void third(long double v)
{
    const int is_finite = v == v;
    O(is_finite ? (const void*)&v : "no number", is_finite ? 10 : 9);
    finite |= (unsigned)is_finite << thirds;
    thirds += 1;
}

// The value as it arrives, and widened: the caller has to extend a narrow argument, and the callee a narrow result.
#define TAKES(d)                                                                                                                                                    \
    void take_##d(d##_t v)                                                                                                                                          \
    {                                                                                                                                                               \
        const long double wide = v;                                                                                                                                 \
        O(&v, d##_z);                                                                                                                                               \
        O(&wide, 10);                                                                                                                                               \
    }                                                                                                                                                               \
    void (*by_pointer_##d)(d##_t) = take_##d;                                                                                                                       \
    void on_stack_##d(int a, int b, int c, int e, int f, int g, double h, double i, double j, double k, double l, double m, double n, double o, d##_t v, int after) \
    {                                                                                                                                                               \
        const long double sum = a + b + c + e + f + g + h + i + j + k + l + m + n + o + after;                                                                      \
        take_##d(v);                                                                                                                                                \
        O(&sum, 10);                                                                                                                                                \
    }                                                                                                                                                               \
    d##_t give_##d(void)                                                                                                                                            \
    {                                                                                                                                                               \
        return g_##d;                                                                                                                                               \
    }                                                                                                                                                               \
    void returned_##d(d##_t (*f)(void))                                                                                                                             \
    {                                                                                                                                                               \
        const d##_t v = f();                                                                                                                                        \
        const long double wide = v;                                                                                                                                 \
        O(&v, d##_z);                                                                                                                                               \
        O(&wide, 10);                                                                                                                                               \
    }
TYPES(TAKES)

#define TAKES_OLD(d)  \
    int old_##d(v)    \
        d##_t v;      \
    {                 \
        O(&v, d##_z); \
        return 0;     \
    }
TAKES_OLD(i)
TAKES_OLD(u)
TAKES_OLD(l)
TAKES_OLD(ul)
TAKES_OLD(x)
TAKES_OLD(ux)
TAKES_OLD(d)
TAKES_OLD(ld)

#define TAKES_NEXT(d)                      \
    {                                      \
        const d##_t v = va_arg(ap, d##_t); \
        O(&v, d##_z);                      \
        break;                             \
    }

void take_variadic(int kind, ...)
{
    va_list ap;
    va_start(ap, kind);
    switch (kind)
    {
        case 0: TAKES_NEXT(i)
        case 1: TAKES_NEXT(u)
        case 2: TAKES_NEXT(l)
        case 3: TAKES_NEXT(ul)
        case 4: TAKES_NEXT(x)
        case 5: TAKES_NEXT(ux)
        case 6: TAKES_NEXT(d)
        case 7: TAKES_NEXT(ld)
    }
    va_end(ap);
}

// What is left in the objects afterwards.
#define LEFT(d)                 \
    O(&g_##d, d##_z);           \
    O(&t_##d, d##_z);           \
    {                           \
        const d##_t v = ta_##d; \
        O(&v, d##_z);           \
    }
#define FIELD_LEFT(d)               \
    {                               \
        const long double v = tb.d; \
        const long double w = gb.d; \
        O(&v, 10);                  \
        O(&w, 10);                  \
    }

static void observe_objects(void)
{
    const int print = prints;
    prints = 0;
    TYPES(LEFT)
    FIELDS(FIELD_LEFT)
    prints = print;
}

// ---------------------------------------------------------------------------------------------------------------
// The rules.

static int operand_is_floating;
static long double operand;
static ux_t operand_bits;

void seen_float(long double v)
{
    operand_is_floating = 1;
    operand = v;
}

void seen_integer(__int128 v)
{
    operand_is_floating = 0;
    operand = v;
    operand_bits = (ux_t)v;
}

void seen_unsigned(ux_t v)
{
    operand_is_floating = 0;
    operand = v;
    operand_bits = v;
}

// Whether a floating value v has one in the type: C cuts off the fraction, and what is left has to be in the range. Anything
// does in _Bool and in a floating type.
static int fits(long double v, const Type* type)
{
    const long double top = type->bits > 0 ? (long double)((ux_t)1 << (type->bits - 1)) : 0;
    return type->bits <= 1 || (type->is_signed ? v > -top - 1 && v < top : v > -1 && v < 2 * top);
}

static const Type* find_type(const char* name)
{
    const Type* type = types;
    while (strcmp(type->name, name) != 0)
    {
        type += 1;
    }
    return type;
}

static int defined(const char* destination)
{
    static const char* const builtin_parameters[][2] = {
        { "popcount", "u" }, { "popcountl", "ul" }, { "popcountll", "ul" }, { "clz", "u" }, { "clzll", "ul" }, { "ctz", "u" },
        { "ctzll", "ul" }, { "bswap16", "us" }, { "bswap32", "u" }, { "bswap64", "ul" },
    };
    const long double h = strcmp(destination, "b") == 0 ? 1 : 3;
    // The largest unsigned __int128 is above every float.
    const int float_holds_it = strcmp(destination, "f") != 0 || operand < 0x1p128L;
    int result = 1;
    switch (unit.rule)
    {
        case ANY: break;
        case CONVERTS: result = operand_is_floating ? fits(operand, find_type(destination)) : float_holds_it; break;
        case ADDS: result = operand_is_floating ? fits(h + operand, find_type(destination)) : float_holds_it; break;
        case ADDS_ATOMICALLY:
        {
            // clang converts a floating operand to the object's type before it adds, and its sanitizer takes an _Atomic type
            // for a signed one. So that --refresh can use the sanitizer, the operand has to fit that as well.
            const Type* const type = find_type(destination);
            const Type as_signed = { type->name, type->bits, 1 };
            result = operand_is_floating ? fits(h + operand, type) && fits(operand, &as_signed) : float_holds_it;
            break;
        }
        case SUBTRACTS: result = operand_is_floating ? fits(h - operand, find_type(destination)) : float_holds_it; break;
        case MULTIPLIES: result = operand_is_floating ? fits(h * operand, find_type(destination)) : float_holds_it; break;
        case DIVIDES: result = operand != 0 && (operand_is_floating ? fits(h / operand, find_type(destination)) : float_holds_it); break;
        case REMAINDERS: result = operand != 0; break;
        case SHIFTS: result = operand >= 0 && operand < 30; break;
        case OPERATES: result = operand_is_floating || float_holds_it; break;
        case QUOTIENTS: result = operand != 0 && (operand_is_floating || float_holds_it); break;
        case CALLS_BUILTIN:
        {
            const char* parameter = "";
            for (unsigned i = 0; i < sizeof(builtin_parameters) / sizeof(builtin_parameters[0]); i += 1)
            {
                parameter = strcmp(builtin_parameters[i][0], destination) == 0 ? builtin_parameters[i][1] : parameter;
            }
            const Type* const type = find_type(parameter);
            const int counts_zeros = strncmp(destination, "clz", 3) == 0 || strncmp(destination, "ctz", 3) == 0;
            result = !operand_is_floating || fits(operand, type);
            if (result && counts_zeros)
            {
                const ux_t value = operand_is_floating ? (ux_t)operand : operand_bits;
                result = (value & (((ux_t)1 << type->bits) - 1)) != 0;
            }
            break;
        }
        case USES_INTEGER:
        {
            const int counts = strncmp(destination, "shift", 5) == 0;
            const int steps = strcmp(destination, "index") == 0 || strcmp(destination, "offset") == 0 || strcmp(destination, "back") == 0 || strcmp(destination, "step") == 0 ||
                              strcmp(destination, "front") == 0 || strcmp(destination, "far") == 0 || strcmp(destination, "inner") == 0;
            const int limit = strcmp(destination, "shiftl") == 0 ? 63 : 31;
            result = counts ? operand >= 0 && operand < limit : steps ? operand >= -300 && operand <= 300 : strcmp(destination, "length") != 0 || (operand > 0 && operand <= 300);
            break;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------
// The program.

// Cuts the names, each with a space behind it, and returns how many there are.
static int cut(const char* names, char text[static 256], const char* name[static 32])
{
    int count = 0;
    snprintf(text, 256, "%s", names);
    for (char* p = strtok(text, " "); p != NULL; p = strtok(NULL, " "))
    {
        name[count] = p;
        count += 1;
    }
    return count;
}

int main(int argc, char** argv)
{
    char text[2][256];
    const char* source[32];
    const char* destination[32];
    const int sources = cut(unit.sources, text[0], source);
    const int destinations = cut(unit.destinations, text[1], destination);
    unsigned by_source[32] = { 0 };
    unsigned by_destination[32] = { 0 };
    static unsigned finite_ones[32][32];
    static unsigned thirds_of[32][32];
    int result = 0;
    const int all = argc > 1;
    (void)argv;
    for (int i = 0; i < 601; i += 1)
    {
        all_bytes[i] = (signed char)(i * 7 + 1);
    }
    for (int k = 0; k < SETS; k += 1)
    {
        for (int s = 0; s < sources; s += 1)
        {
            set(k);
            unit.see[s]();
            for (int d = 0; d < destinations; d += 1)
            {
                if (defined(destination[d]))
                {
                    set(k);
                    observed = 0x811C9DC5u;
                    prints = all;
                    if (all)
                    {
                        printf("%s %s %d: ", source[s], destination[d], k);
                    }
                    thirds = 0;
                    finite = 0;
                    unit.functions[s * destinations + d]();
                    finite_ones[s][d] |= finite;
                    thirds_of[s][d] = thirds;
                    prints = 0;
                    observe_objects();
                    if (all)
                    {
                        printf("%08x\n", observed);
                    }
                    by_source[s] = (by_source[s] ^ observed) * 0x01000193u;
                    by_destination[d] = (by_destination[d] ^ observed) * 0x01000193u;
                }
            }
        }
    }
    for (int s = 0; !all && s < sources; s += 1)
    {
        printf("%s:%08x ", source[s], by_source[s]);
    }
    for (int d = 0; !all && d < destinations; d += 1)
    {
        printf("%s%s:%08x%s", d == 0 ? "/ " : "", destination[d], by_destination[d], d + 1 < destinations ? " " : "\n");
        for (int s = 0; s < sources; s += 1)
        {
            result = finite_ones[s][d] == (1u << thirds_of[s][d]) - 1 ? result : 3;
        }
    }
    return result;
}
