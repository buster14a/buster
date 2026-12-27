// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// One arithmetic for every constant (#6202, C1): each operation in its operands' own type, wherever an integer constant or an
// initializer stands, and `#if`'s in intmax_t. const_arith_main.c prints every value; the values suite compares them with clang's.

// `#if`: a shift out of range gives 0, or -1, and a division by zero counts only where it is evaluated (#6226).
#if (1 << 64) == 0 && (1 >> 64) == 0 && (1u << 64) == 0 && (1 << -1) == 0 && (1 << 200) == 0
#define IF_SHIFT 1
#else
#define IF_SHIFT 0
#endif
#if (-1 >> 64) == -1 && (-8 >> 63) == -1 && (-1u >> 64) == 0 && (1 << 63) < 0 && (1u << 63) > 0
#define IF_SIGN 1
#else
#define IF_SIGN 0
#endif
#if 1 || (1 / 0)
#define IF_OR 1
#else
#define IF_OR 0
#endif
#if 0 && (1 % 0)
#define IF_AND 0
#else
#define IF_AND 1
#endif
#if 0 ? 1 / 0 : (1 ? 7 : 1u / 0) == 7
#define IF_SELECT 1
#else
#define IF_SELECT 0
#endif
#define ZERO 0
#define QUOTIENT(a) ((a) / ZERO)
#if 1 || QUOTIENT(3) == 3
#define IF_MACRO 1
#else
#define IF_MACRO 0
#endif
#define BOTH(a, b) ((a) && (b))
#define CHOOSE(a, b, c) ((a) ? (b) : (c))
#if !BOTH(0, QUOTIENT(3)) && CHOOSE(1, 1, QUOTIENT(3)) && CHOOSE(0, 1 % ZERO, 1) && BOTH(1, 1 || QUOTIENT(3))
#define IF_NESTED 1
#else
#define IF_NESTED 0
#endif
#if 0xffffffffu + 1 != 0 && -1 > 0u && (-9223372036854775807 - 1) / -1 < 0 && (-9223372036854775807 - 1) % -1 == 0
#define IF_WIDE 1
#else
#define IF_WIDE 0
#endif
#if (0 && (1 / 0, 2)) == 0 && (-7 / 2) == -3 && (-7 % 2) == -1 && (~0u >> 1) == 9223372036854775807 && (0 ? -1 : 0u) - 1 > 0 && \
    (1 ? -1 : 0u) > 0 && (-8 >> 1u) == -4 && (1u < 2u) - 2 < 0 && -(1u << 63) > 0 && (-8 >> -1) == -1
#define IF_REST 1
#else
#define IF_REST 0
#endif
// A constant without a U suffix is an intmax_t in `#if` where it fits, though it is an unsigned int elsewhere (#6212).
#define BASE_HEX 0x80000000
#define BASE_OCTAL 037777777777
#define BASE_U 0x80000000u
#define SAME(a) a
#define JOINED(a, b) a##b
#if -1 < 0x80000000 && -1 < BASE_HEX && SAME(BASE_OCTAL) > -1 && ~BASE_HEX < 0 && JOINED(0xffff, ffff) > -1 && 0b11111111111111111111111111111111 > -1
#define IF_BASE 1
#else
#define IF_BASE 0
#endif
#if -1 > 0x80000000u && -1 > BASE_U && SAME(BASE_U) < -1 && ~BASE_U > 0 && JOINED(0x80000000, u) < -1 && -1 > 0x8000000000000000
#define IF_BASE_U 1
#else
#define IF_BASE_U 0
#endif
#define SUFFIX_TOP 0x8000000000000000LL
#define SUFFIX_ALL 0xffffffffffffffffL
#define SUFFIX_OCTAL 01777777777777777777777l
#define SUFFIX_MAX 0x7fffffffffffffffL
#if SUFFIX_TOP > 0 && SAME(SUFFIX_ALL) > 0 && SUFFIX_OCTAL >> 63 == 1 && ~SUFFIX_MAX < 0
#define IF_SUFFIX 1
#else
#define IF_SUFFIX 0
#endif
int arith_if[] = { IF_SHIFT, IF_SIGN, IF_OR, IF_AND, IF_SELECT, IF_MACRO, IF_NESTED, IF_WIDE, IF_REST, IF_BASE, IF_BASE_U, IF_SUFFIX };

enum
{
    E_PRODUCT = (int)(1.5 * 2),
    E_SUM = (int)(0.5 + 0.6),
    E_NEGATIVE = (int)-2.9,
    E_COMPARES = 0.5 < 1,
    E_FLOAT = (int)(16777216.0f + 1.0f),
    E_LONG_DOUBLE = (int)((9007199254740993.0l - 9007199254740992.0l) * 5),
    E_BINARY128 = (int)((0x1p100q + 1 - 0x1p100q) * 3),
    E_OVERFLOWS = __INT_MAX__ + 1 < 0,
    E_SHIFTS = 1 << 31 < 0,
    E_UNEVALUATED = 1 ? 3 : 1 / 0,
    E_WIDE = (int)(((__int128)1 << 70) >> 68),
    E_WIDE_UNSIGNED = (int)((unsigned __int128)-1 >> 121),
    E_BOOL = (_Bool)0.25 + (_Bool)256,
    E_TRUTH = !0.0 + !0.5 * 10,
    E_ELVIS = (int)(0.0 ?: 2.5) + (3 ?: 1 / 0),
    E_GENERIC = _Generic(0, int: (int)(0.5 + 0.6), default: 9),
};
int arith_enum[] = { E_PRODUCT, E_SUM, E_NEGATIVE, E_COMPARES, E_FLOAT, E_LONG_DOUBLE, E_BINARY128, E_OVERFLOWS, E_SHIFTS, E_UNEVALUATED, E_WIDE, E_WIDE_UNSIGNED, E_BOOL, E_TRUTH, E_ELVIS, E_GENERIC };

char arith_extent[(int)(1.5 * 2) + 1];
struct Widths
{
    unsigned a : (int)(1.25 * 4);
    unsigned b : 1 ? 6 : 1 / 0;
};
int arith_array[(int)(2.5 + 2.5)] = { [(int)(0.5 * 4)] = 7, [1 ? 4 : 1 / 0] = 9 };
unsigned long arith_sizes[] = {
    sizeof(arith_extent),
    sizeof(arith_array),
    __builtin_offsetof(struct { int n; int a[8]; }, a[(int)(0.5 + 1.6)]),
    1 ? 3 : __builtin_offsetof(struct { int a[8]; }, a[1 / 0]),
    // An L or LL suffix in a macro's body leaves the constant its unsigned types (#6212).
    SUFFIX_TOP >> 4,
    SUFFIX_ALL / 3,
    SAME(SUFFIX_OCTAL) % 10,
    JOINED(0x8000000000000000, LL) >> 8,
    ~SUFFIX_MAX >> 4,
    SUFFIX_TOP > 0,
    SUFFIX_ALL > -1l,
    _Generic(SUFFIX_TOP, long: 1, unsigned long: 2, long long: 3, unsigned long long: 4, default: 5),
    _Generic(SUFFIX_ALL, long: 1, unsigned long: 2, long long: 3, unsigned long long: 4, default: 5),
    _Generic(SUFFIX_MAX, long: 1, unsigned long: 2, long long: 3, unsigned long long: 4, default: 5),
};

unsigned long arith_suffix(int i, long x)
{
    unsigned long r = SUFFIX_TOP >> i;
    r += x < SUFFIX_ALL ? 1 : 2;
    r += (x | SUFFIX_TOP) / 5;
    return r;
}

// A float literal is rounded once, not through a double (#6263).
float arith_float[] = {
    0.5000000298023224f,
    1.00000017881393432617187499f,
    1.00000017881393432617187501f,
    0x1.000002fffffffffffp0f,
    0x1.000001p0f,
    0x1.000003p0f,
    0x1.00000100000000000001p0f,
    7.0064923216240854e-46f,
    7.0064923216240861e-46f,
    1.1754942807573643e-38f,
    0x1.7fffffffffffffffffp-149f,
    0.1f,
    3.4028235677973366e38f - 0.0f,
    (float)(1.0f / 3.0f * 3.0),
    16777217,
    1 ? 16777217 : 0.0f,
};

_Complex double arith_complex[] = {
    (1.0 + 2.0i) * (3.0 - 4.5i),
    (1.0 + 2.0i) / (3.0 - 4.5i),
    (1e200 + 1e200i) / (1e200 + 2e200i),
    (1e-320 + 1.0i) / (3e-310 + 1e-309i),
    (0.1 + 0.2i) * (0.3 + 0.7i),
    1.0 / (0.3 + 0.7i),
    (1.0 + 2.0i) / 0.0,
    (1e308 * 10 + 1.0i) * (2.0 + 3.0i),
    (2.0 + 3.0i) / (1e308 * 10 + 1.0i),
    ~(1.0 + 2.0i) - 3.0i,
};
_Complex float arith_complex_float[] = {
    (0.1f + 0.2if) * (0.3f + 0.7if),
    (0.1f + 0.2if) / (0.3f + 0.7if),
    (1e30f + 1e30if) / (1e30f - 1e30if),
};
_Complex long double arith_complex_long[] = {
    (0.1l + 0.2il) * (0.3l + 0.7il),
    (0.1l + 0.2il) / (0.3l + 0.7il),
};

static int table[8];
long arith_address[] = {
    &table[3] - &table[1],
    &table[3] > &table[1],
    (&table[3] - &table[0]) * 2 + (long)(1.5 * 2),
    &table[3] - &table[0] ? 2 : 1.5,
    1 ? 1 : table[1] * 0.5,
    0 && table[1] * 0.5,
    "abcd"[2],
    *(&"abcd"[3] - 1),
    L"ab"[1] + "ab"[2],
    (long)(char*)8 + 1,
    (__int128)-1 < 0,
    (unsigned __int128)1 << 64 > 0xffffffffffffffff,
};
double arith_mixed[] = { "ab"[1] * 1.5, sizeof(int) / 8.0, 7 / 2 * 1.0, 0xffffffffffffffff, (unsigned __int128)-1, (__int128)-1, -(1 ? 0.0 : 1), 1 / 3.0f };

// An empty struct has no size, so a step over one moves nothing; GNU C steps over a function by 1, whatever its type.
struct Empty
{
};
struct Holder
{
    int before;
    struct Empty empty[3];
};
struct Empty arith_empties[4];
struct Empty arith_empty_rows[2][3];
struct Holder arith_holders[2];
struct Empty arith_returns_empty(void);
void* arith_steps[] = {
    &arith_empties[2],
    arith_empties + 3,
    3 + arith_empties,
    &arith_empties[3] - 1,
    (char*)(arith_empties + 2) + 1,
    arith_empty_rows + 1,
    &arith_empty_rows[1][2],
    &arith_empty_rows + 1,
    &arith_holders[1].empty[1],
    arith_holders[1].empty + 2,
    arith_returns_empty + 2,
    (void*)arith_holders + 3,
    (struct Holder (*)(struct Holder))arith_holders + 3,
    (int (*)(int, long))arith_holders + 5,
    (int (**)(int, long))arith_holders + 2,
    (void (*)(void))arith_holders - 1,
};
struct Empty arith_returns_empty(void)
{
    return arith_empties[0];
}

int arith_switch(int i)
{
    int r = 0;
    switch (i)
    {
        case (int)(1.5 * 2): r = 1; break;
        case 1 ? 5 : 1 / 0: r = 2; break;
        case (__INT_MAX__ + 1 < 0) + 10: r = 3; break;
    }
    return r;
}

float arith_automatic(void)
{
    const float f = 0.5000000298023224f;
    return f;
}

int arith_widths(void);
int (*const arith_function)(void) = *(arith_widths + 0);

int arith_widths(void)
{
    struct Widths w = { 0 };
    w.a = ~0u;
    w.b = ~0u;
    return (int)(w.a * 100 + w.b);
}

const unsigned arith_counts[] = {
    sizeof(arith_if) / sizeof(int),
    sizeof(arith_enum) / sizeof(int),
    sizeof(arith_array) / sizeof(int),
    sizeof(arith_sizes) / sizeof(long),
    sizeof(arith_float) / sizeof(float),
    sizeof(arith_complex) / sizeof(double),
    sizeof(arith_complex_float) / sizeof(float),
    sizeof(arith_complex_long) / sizeof(long double),
    sizeof(arith_address) / sizeof(long),
    sizeof(arith_mixed) / sizeof(double),
};
