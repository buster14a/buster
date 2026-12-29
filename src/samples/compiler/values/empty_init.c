// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `{}` as the initializer of a scalar inside an object (GNU C and C23, #6388): 0, in static and automatic objects, and in the place of a value that
// the element had, of every type, for a range and in braces of its own.
int printf(const char*, ...);

typedef int V4[4] __attribute__((aligned(16)));
typedef enum { E0, E1 } E;
typedef struct { unsigned a : 3, b : 5, c : 7; } Bits;
typedef struct { int a, b; } Pair;
typedef struct { Pair pair[2]; struct { int x, y; }; union { int i; float f; }; int* p; } Mixed;

static int target;

static int s_first[2] = { {}, 1 };
static int s_open[] = { 1, 2, {} };
static int s_again[4] = { 1, 2, 3, [1] = {}, 9 };
static int s_range[6] = { [0 ... 5] = 7, [1 ... 3] = {}, [2] = 5, [4] = {{}} };
static int s_rows[2][2] = { { 1, {} }, { {}, 4 } };
static int s_elided[2][2] = { 1, {}, 3, {} };
static int* s_pointers[4] = { &target, &target, [3] = &target, [1] = {} };
static const char* s_strings[3] = { "a", "b", "c", [1] = {} };
static double s_doubles[3] = { 1.5, 2.5, 3.5, [1] = {} };
static long double s_long[2] = { 1.5L, 2.0L, [0] = {} };
static __int128 s_wide[2] = { 1, 2, [0] = {} };
static Bits s_bits[2] = { [0 ... 1] = { 5, 9, 33 }, [0].b = {}, [1] = { 1, {}, 2 } };
static Mixed s_mixed = { { { 1, 2 }, { {}, 4 } }, { {}, 6 }, .i = 7, .f = {}, .p = &target, .pair[0].b = {}, .p = {} };
static _Thread_local int s_thread[3] = { 1, {}, 3 };
static int* s_literal = (int[3]){ 1, 2, 3, [1] = {} };
static const int s_value[3] = { 4, 5, 6, [1] = {} };
static int s_uses = 100 * s_value[1] + s_value[0] + s_value[2];

__attribute__((noinline)) static void ei_static(void)
{
    static int inner[] = { 1, {}, 3, [0] = {} };
    printf("%d %d | %d %d %d %d\n", s_first[0], s_first[1], (int)sizeof s_open, s_open[0], s_open[1], s_open[2]);
    printf("%d %d %d %d\n", s_again[0], s_again[1], s_again[2], s_again[3]);
    printf("%d %d %d %d %d %d\n", s_range[0], s_range[1], s_range[2], s_range[3], s_range[4], s_range[5]);
    printf("%d %d %d %d | %d %d %d %d\n", s_rows[0][0], s_rows[0][1], s_rows[1][0], s_rows[1][1], s_elided[0][0], s_elided[0][1], s_elided[1][0], s_elided[1][1]);
    printf("%d %d %d %d | %s %d %s\n", s_pointers[0] != 0, s_pointers[1] != 0, s_pointers[2] != 0, s_pointers[3] != 0, s_strings[0], s_strings[1] != 0, s_strings[2]);
    printf("%f %f %f | %Lf %Lf | %d %d\n", s_doubles[0], s_doubles[1], s_doubles[2], s_long[0], s_long[1], (int)s_wide[0], (int)s_wide[1]);
    printf("%d %d %d | %d %d %d\n", s_bits[0].a, s_bits[0].b, s_bits[0].c, s_bits[1].a, s_bits[1].b, s_bits[1].c);
    printf("%d %d %d %d | %d %d | %d %d\n", s_mixed.pair[0].a, s_mixed.pair[0].b, s_mixed.pair[1].a, s_mixed.pair[1].b, s_mixed.x, s_mixed.y, s_mixed.i, s_mixed.p != 0);
    printf("%d %d %d | %d %d %d | %d\n", s_thread[0], s_thread[1], s_thread[2], s_literal[0], s_literal[1], s_literal[2], s_uses);
    printf("%d %d %d %d\n", (int)sizeof inner, inner[0], inner[1], inner[2]);
}

#define EI_TRIPLE(name, type, format)                                                                       \
    __attribute__((noinline)) static void ei_##name(int n)                                                  \
    {                                                                                                       \
        type s[4] = { n, n, n, n, [1] = {}, [2] = {{}} };                                                   \
        printf(#name " " format " " format " " format " " format "\n", s[0], s[1], s[2], s[3]);             \
    }
EI_TRIPLE(bool, _Bool, "%d")
EI_TRIPLE(char, char, "%d")
EI_TRIPLE(short, short, "%d")
EI_TRIPLE(int, int, "%d")
EI_TRIPLE(long, long, "%ld")
EI_TRIPLE(enum, E, "%d")
EI_TRIPLE(float, float, "%f")
EI_TRIPLE(double, double, "%f")
EI_TRIPLE(long_double, long double, "%Lf")
EI_TRIPLE(volatile, volatile int, "%d")

__attribute__((noinline)) static void ei_automatic(int n)
{
    int* p[3] = { &n, &n, &n, [1] = {} };
    __int128 w[3] = { n, n, n, [1] = {} };
    printf("%d %d %d | %d %d %d\n", p[0] != 0, p[1] != 0, p[2] != 0, (int)w[0], (int)w[1], (int)w[2]);
    int r[6] = { [0 ... 5] = n, [1 ... 3] = {}, [2] = 5, [4] = {{}} };
    printf("%d %d %d %d %d %d\n", r[0], r[1], r[2], r[3], r[4], r[5]);
    Bits b = { n, n, n, .b = {} };
    printf("%d %d %d\n", b.a, b.b, b.c);
    Mixed m = { { { n, n }, { {}, n } }, { {}, n }, { n }, .p = &n, .pair[0].b = {}, .y = {}, .x = n, .p = {} };
    printf("%d %d %d %d | %d %d | %d %d\n", m.pair[0].a, m.pair[0].b, m.pair[1].a, m.pair[1].b, m.x, m.y, m.i, m.p != 0);
    V4 v = { n, n, n, n, [3] = {} };
    printf("%d %d\n", v[2], v[3]);
    const int* l = (int[3]){ n, n, n, [1] = {} };
    printf("%d %d %d\n", l[0], l[1], l[2]);
    Pair pair = { n, n };
    struct { Pair in; int c; } whole = { pair, n, .in.b = {} };
    printf("%d %d %d\n", whole.in.a, whole.in.b, whole.c);
}

// buster-opt leaves this one to -O0's code.
__attribute__((noinline)) static void ei_union(int n)
{
    Mixed u = { .i = n, .f = {} };
    printf("%d\n", u.i);
}

void ei_run(int n)
{
    ei_static();
    ei_bool(1);
    ei_char(n);
    ei_short(n);
    ei_int(n);
    ei_long(n);
    ei_enum(E1);
    ei_float(n);
    ei_double(n);
    ei_long_double(n);
    ei_volatile(n);
    ei_automatic(n);
    ei_union(n);
}
