// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Integer constant expressions in each place that wants one, by the reader that initializers have (#6202, slice C3): enumerators, widths,
// extents, designators, labels, assertions, alignments and null pointer constants. And the builtins that fold, in code (#6123, #6162).
// const_contexts_main.c runs it.

int printf(const char* format, ...);

const int cx_five = 5;
const struct
{
    int a[3];
    unsigned char b;
} cx_record = { { 1, 2, 3 }, 4 };
int cx_variable;
unsigned cx_unsigned;
double cx_double;
int cx_calls;

int cx_call(void);

enum
{
    CX_A = cx_five * 2,
    CX_B = cx_record.a[2] + cx_record.b,
    CX_C = (int){ 3 },
    CX_D = __builtin_strlen("four") + __builtin_popcount(7),
    CX_E = 1 ? 3 : cx_call(),
    CX_F = 0 && cx_variable,
    CX_G = 1 ? 6 : (cx_variable = 1, 0),
    CX_H = __builtin_choose_expr(1, 7, cx_call()),
    CX_I = __builtin_types_compatible_p(int, const int),
    CX_J = __builtin_constant_p(cx_five),
    CX_K = __builtin_constant_p(cx_variable) ? cx_variable : 8,
    CX_L = sizeof(int (*)[cx_variable]),
    CX_M = ((struct { int x[2]; }){ { 9, 10 } }).x[1],
    CX_N = __builtin_constant_p((int){ 3 }),
    CX_O = (1 ? -1 : cx_unsigned) > 0, // the operand that isn't taken makes it unsigned
    CX_P = (int)((1 ? 3 : cx_double) / 2 * 4),
};

struct CxWidths
{
    unsigned a : cx_five;
    unsigned b : __builtin_ctz(8);
    unsigned c : 1 ? 4 : cx_call();
    unsigned : 0;
    unsigned d : (int){ 7 };
};

int cx_file[cx_five], cx_file_second[cx_five], (*cx_file_third)[(1, 2)]; // the second one had no elements
typedef int CxFirst[cx_five], CxSecond[(int)(1.5 + 2)];
int cx_extents[__builtin_popcount(255)][1 ? 2 : cx_variable];
int cx_designated[] = { [cx_five] = 1, [cx_record.a[1] ... (int){ 3 }] = 2 };
_Static_assert(cx_five == 5 && cx_record.b == 4, "");
_Static_assert(__builtin_types_compatible_p(__typeof__(&cx_file), int (*)[5]), "");
_Alignas(__builtin_choose_expr(1, 64, 0)) char cx_aligned;
int cx_attribute __attribute__((aligned(__builtin_popcount(15) * 8)));

int cx_label(int x)
{
    int result = 0;
    switch (x)
    {
        case cx_five: result = 1; break;
        case cx_record.a[0] ... cx_record.a[2]: result = 2; break;
        case (int){ 9 }: result = 3; break;
        case 1 ? 12 : 13: result = 4; break;
        case __builtin_bswap32(1): result = 5; break;
        default: break;
    }
    return result;
}

// An array in a function has a variable length where its size has a value but isn't a constant expression, and a fixed one where it can't vary.
int cx_block(int n)
{
    const int size = 3;
    int varies[size];
    static int fixed[size];
    int filled[size] = { 1, 2 };
    typedef int Row[__builtin_choose_expr(1, 4, 0)];
    Row row = { 5 };
    for (int i = 0; i < size; i += 1)
    {
        varies[i] = n + i;
    }
    enum
    {
        INNER = size + 1
    };
    return (int)sizeof varies + (int)sizeof fixed * 10 + (int)sizeof filled * 100 + (int)sizeof row * 1000 + varies[2] + filled[1] + row[0] + INNER + fixed[0];
}

#define CX_KIND(e) _Generic((e), int*: 1, void*: 2, default: 3)
int cx_nulls(int* p)
{
    int zero = 0;
    int kinds = CX_KIND(1 ? p : (void*)(2 - 2));
    kinds = kinds * 10 + CX_KIND(1 ? p : (void*)(sizeof(int) - 4));
    kinds = kinds * 10 + CX_KIND(1 ? p : (void*)(0 * (1 << 99)));
    kinds = kinds * 10 + CX_KIND(1 ? p : (void*)__builtin_constant_p(cx_variable));
    kinds = kinds * 10 + CX_KIND(1 ? p : (void*)(long)zero);
    kinds = kinds * 10 + CX_KIND(1 ? p : (void*)(0 && cx_variable));
    kinds = kinds * 10 + CX_KIND(1 ? p : (void*)1);
    return kinds;
}

// Linux's __is_constexpr.
#define CX_IS_CONSTEXPR(x) (sizeof(int) == sizeof(*(8 ? ((void*)((long)(x) * 0l)) : (int*)8)))
#define CX_MAX(a, b) __builtin_choose_expr(CX_IS_CONSTEXPR(a) && CX_IS_CONSTEXPR(b), (a) > (b) ? (a) : (b), cx_larger(a, b))
int cx_larger(int a, int b)
{
    cx_calls += 1;
    return a > b ? a : b;
}

struct CxPair
{
    int a;
    int b;
};

// The type name after `sizeof` and `_Alignof` is no cast, so what follows it is an operator of the whole expression.
_Static_assert(_Generic((sizeof(int) ? 0 : 8), int: 1, default: 0), "a conditional");
_Static_assert(_Generic((sizeof(char[4]) ? 'a' : 2.5), double: 1, default: 0), "a conditional of a double");
_Static_assert(_Generic((_Alignof(int) == 4), int: 1, default: 0), "a comparison");
_Static_assert(_Generic((sizeof(int) && cx_calls), int: 1, default: 0), "a logical operator");
_Static_assert(_Generic((sizeof(int) + 1), unsigned long: 1, default: 0), "a sum");
_Static_assert(sizeof(__typeof__(sizeof(int[2]) ? (char)1 : (char)2)) == 4, "typeof");

// The structure that a builtin chooses, as an element with its braces left out.
const struct CxPair cx_pairs[2] = { { 1, 2 }, { 3, 4 } };
struct CxPair cx_chosen[] = { __builtin_choose_expr(0, 5, cx_pairs[1]), __builtin_choose_expr(1, 6, cx_pairs[1]), __builtin_popcount(7) };

// The operand between `?` and `:` is a whole expression (C17 6.5.15), so a comma or an assignment can stand in it without parentheses.
enum { CX_COMMA = 0 ? 1, 2 : 3, CX_COMMA_TAKEN = 1 ? 1, 2 : 3, CX_COMMA_BUILTIN = 0 ? __builtin_strlen("a"), 2 : 4, CX_COMMA_CALL = 0 ? cx_calls = 1, 2 : 5 };
enum { CX_COMMA_NESTED = 0 ? 0 ? 5, 6 : 7, 8 : 9, CX_COMMA_AFTER = 10 };
_Static_assert(0 ? 1, 0 : 1, "the comma is the operand's");
struct CxComma { unsigned a : 0 ? 1, 2 : 3; unsigned b : 1 ? 4 : 5; } cx_comma_fields = { ~0u, ~0u };
int cx_comma[] = { [0 ? 1, 2 : 1] = 0 ? 1.5, 6 : 7, 8, 0 ? __builtin_strlen("a"), 2 : 9 };
const char* cx_comma_text[] = { 0 ? "ab", "cd" : "ef", "gh" };
_Alignas(0 ? 1, 2 : 32) char cx_comma_aligned;
int cx_comma_code(int n)
{
    int* p = 0;
    static int sizes[0 ? 1, 2 : 3];
    // Only a comma that isn't evaluated leaves an integer constant expression, and with it a null pointer constant.
    const int nulls = _Generic(1 ? p : (void*)(0 ? 2, 3 : 0), int*: 1, void*: 2) * 10 + _Generic(1 ? p : (void*)(1 ? 2, 0 : 3), int*: 1, void*: 2);
    switch (n)
    {
        case 0 ? 1, 2 : 3: return nulls;
        case 0 ? 1.0, 2 : 4 ... 6: return (int)sizeof sizes;
    }
    return __builtin_choose_expr(0 ? 1, 0 : 1, _Generic(0 ? 1, 2 : 3.0, double: 5, default: 6), n);
}

// Builtins that fold, in code that runs: nothing in what isn't chosen or asked about is evaluated.
int cx_code(int n, struct CxPair* pair, double d)
{
    int side = 0;
    int result = __builtin_constant_p(3) + __builtin_constant_p(n) * 10 + __builtin_constant_p(side++) * 100;
    __builtin_choose_expr(1, pair->a, d) = 20;
    result += __builtin_choose_expr(sizeof(n) == 4, n, side++);
    result += *&__builtin_choose_expr(0, d, pair->b) * 2;
    result += __builtin_types_compatible_p(__typeof__(n), int) * 1000 + __builtin_types_compatible_p(__typeof__(d), int) * 2000;
    result += (int)(__builtin_choose_expr(0, pair, d) * 4) + CX_MAX(6, 7) + CX_MAX(n, 7);
    result += __builtin_constant_p((int){ n }) * 100000 + sizeof(__builtin_choose_expr(1, *pair, 0)) + _Generic(__builtin_choose_expr(1, d, 0), double: 40000, default: 0);
    if (__builtin_constant_p(n) && n > 0)
    {
        result += 1000000;
    }
    return result + side + pair->a;
}

int const_contexts_run(void)
{
    struct CxPair pair = { 1, 30 };
    struct CxWidths widths = { 255, 255, 255, 255 };
    printf("%d %d %d %d %d %d %d %d\n", CX_A, CX_B, CX_C, CX_D, CX_E, CX_F, CX_G, CX_H);
    printf("%d %d %d %d %d %d %d %d\n", CX_I, CX_J, CX_K, CX_L, CX_M, CX_N, CX_O, CX_P);
    printf("%u %u %u %u %d\n", widths.a, widths.b, widths.c, widths.d, (int)sizeof widths);
    printf("%d %d %d", (int)sizeof cx_file, (int)sizeof cx_extents, (int)sizeof cx_designated);
    printf(" %d %d %d %d\n", (int)sizeof cx_file_second, (int)sizeof *cx_file_third, (int)sizeof(CxFirst), (int)sizeof(CxSecond));
    for (int i = 0; i < 6; i += 1)
    {
        printf(" %d", cx_designated[i]);
    }
    printf("\n%d %d\n", (int)((unsigned long)&cx_aligned % 64), (int)((unsigned long)&cx_attribute % 32));
    printf("%d %d %d %d %d %d %d\n", cx_label(5), cx_label(1), cx_label(3), cx_label(9), cx_label(12), cx_label(16777216), cx_label(4));
    printf("%d %d %d\n", cx_block(1), cx_nulls(cx_file), cx_code(11, &pair, 2.5));
    printf("%d %d\n", cx_calls, pair.a);
    printf("%d %d %d %d %d %d %d %d %d\n", CX_COMMA, CX_COMMA_TAKEN, CX_COMMA_BUILTIN, CX_COMMA_CALL, CX_COMMA_NESTED, CX_COMMA_AFTER, cx_comma_fields.a, cx_comma_fields.b,
           (int)((unsigned long)&cx_comma_aligned % 32));
    printf("%d %d %d %d %s %s %d %d %d\n", (int)(sizeof cx_comma / sizeof cx_comma[0]), cx_comma[1], cx_comma[2], cx_comma[3], cx_comma_text[0], cx_comma_text[1], cx_comma_code(3),
           cx_comma_code(5), cx_comma_code(9));
    printf("%d %d %d %d %d\n", (int)(sizeof cx_chosen / sizeof cx_chosen[0]), cx_chosen[0].a, cx_chosen[0].b, cx_chosen[1].a, cx_chosen[1].b);
    return 0;
}
