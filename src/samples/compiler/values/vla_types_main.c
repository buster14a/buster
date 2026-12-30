// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what vla_types.c computes; the values suite builds this with clang.
#include <stdint.h>

int printf(const char* format, ...);

struct VtSizes
{
    int n;
};

long vt_typedef(int n, int m);
int vt_effects(int n);
unsigned vt_three(int x, int y, int z, int64_t a[x][y][z], int (*p)[y][z]);
int vt_cast(void* v, int n);
int vt_cast_sizes(int a, int b, char* p);
int vt_pairs(int n);
double vt_elements(int n);
int vt_volatile(int n);
int vt_aligned(int n);
long vt_composite(int n, int m, int c, int (*open)[][n], int (*all)[3][m], int (*five)[3][5]);
int vt_open(int n, int m, int (*open)[][n], int deep[][n][m]);
int vt_prototype(int n, int c, int (*(*old)[n])(), int (*(*new)[n])(double), int (*(*rows)[][n])(), int (*(*all)[2][n])(double));
int vt_bounds(int n, int c, void* first, void* second);
int vt_sizes(struct VtSizes* s, int k[], int64_t n, uint8_t u, int16_t h, unsigned x, _Bool b);
int vt_typeof(int n);
int vt_names(int a);
int vt_values(int n, int c);
int vt_initializers(int n);
int vt_declarators(int n);
int vt_before(int n);
double vt_middle(int n, double x);
int vt_square(int n, int a[n][n]);
int vt_star(int n, int a[n][n]);
int vt_inlines(int n, double d[2][3], int a[n][n]);
int vt_many(int a, int b, int c, int d, int e, int f, int g, int (*p)[g], float x, int q[g][a]);
int vt_callback(int n, int (*cb)(int k, int a[k][k]), int a[n][n]);
int vt_variadic(int n, int a[n][n], ...);
int vt_entry_one(int i, int* a);
int vt_entry_two(int i, int k, int a[*][*]);
int vt_entry_inner(int i, int a[3][*]);
int vt_entry_pointer(int i, int (*a)[*]);
int vt_entries(void);
int vt_old_style();
int vt_old_effect();
int vt_static_pointer(int n);
int vt_own_extent(int* counter, int n);
int vt_own_size(int* counter, int n);
int vt_own_pointer(int* counter, int n, void* cells);
int vt_static_type(int n);

int vt_nested(int m, int (*v)[3]);
int vt_once(int n, int* v);

static int vt_twice(double x)
{
    return (int)(x * 2.0);
}

static void expect(const char* what, long got, long wanted)
{
    printf("%s %ld%s\n", what, got, got == wanted ? "" : ", which is WRONG");
}

int main(void)
{
    int64_t a[2][3][4];
    int b[2][3][4];
    int z[24];
    int s[4][4];
    int g[3][7];
    double d[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
    struct VtSizes three = { 3 };
    for (int i = 0; i < 24; i++)
    {
        z[i] = i * i;
    }
    for (int i = 0; i < 16; i++)
    {
        s[i / 4][i % 4] = i * 3;
    }
    for (int i = 0; i < 21; i++)
    {
        g[i / 7][i % 7] = i;
    }
    printf("typedef %ld\n", vt_typedef(5, 4));
    printf("effects %d\n", vt_effects(4));
    printf("three %u\n", vt_three(2, 3, 4, a, b));
    printf("cast %d\n", vt_cast(z, 4));
    expect("a cast's sizes", vt_cast_sizes(1, 0, (char[]){ 7, 2, 3, 9 }), 5 - 2 - 300);
    printf("elements %d %f %d %d\n", vt_pairs(5), vt_elements(6), vt_volatile(4), vt_aligned(7));
    printf("sizes %d\n", vt_sizes(&three, (int[]){ 2, 5 }, 5, 200, 3, 7, 1));
    printf("typeof %d %d\n", vt_typeof(5), vt_names(3));
    printf("values %d %d %d\n", vt_values(4, 0), vt_values(4, 1), vt_initializers(4));
    // Each object has the type that the function names, and each answer is written down beside what it gives.
    int three_rows[3][5] = { { 0, 1, 2, 3, 4 }, { 5, 6, 7, 8, 9 }, { 10, 11, 12, 13, 14 } };
    int rows[4][5] = { { 0, 1, 2, 3, 4 }, { 5, 6, 7, 8, 9 }, { 10, 11, 12, 13, 14 }, { 15, 16, 17, 18, 19 } };
    int deep[1][5][4] = { { { 0, 1, 2, 3 }, { 4, 5, 6, 7 }, { 8, 9, 10, 11 }, { 12, 13, 14, 15 }, { 16, 17, 18, 19 } } };
    // 60 for each of the three sizes, 20 for a row, and 14 from the last row.
    expect("composite, open first", vt_composite(5, 5, 1, &three_rows, &three_rows, &three_rows), 60 + 60 * 100 + 60 * 10000 + 14 + 20 * 1000000);
    expect("composite, open second", vt_composite(5, 5, 0, &three_rows, &three_rows, &three_rows), 60 + 60 * 100 + 60 * 10000 + 14 + 20 * 1000000);
    expect("open", vt_open(5, 4, &rows, deep), 11 + 80 + 19 * 100 + 80 * 10000);
    int (*twice[3])(double) = { vt_twice, vt_twice, vt_twice };
    int (*pairs[2][3])(double) = { { vt_twice, vt_twice, vt_twice }, { vt_twice, vt_twice, vt_twice } };
    expect("prototype, old first", vt_prototype(3, 1, (int (*(*)[3])())&twice, &twice, (int (*(*)[2][3])())&pairs, &pairs), 6 + 8 * 100 + 10 * 10000 + 12 * 1000000);
    expect("prototype, old second", vt_prototype(3, 0, (int (*(*)[3])())&twice, &twice, (int (*(*)[2][3])())&pairs, &pairs), 6 + 8 * 100 + 10 * 10000 + 12 * 1000000);
    expect("bounds, old first", vt_bounds(3, 1, &pairs, &pairs), 14 + 48 * 100 + 24 * 100000);
    expect("bounds, old second", vt_bounds(3, 0, &pairs, &pairs), 14 + 48 * 100 + 24 * 100000);
    printf("declarators %d %d %f\n", vt_declarators(6), vt_before(4), vt_middle(3, 1.25));
    printf("nested %d %d %d\n", vt_nested(5, (int (*)[3])(z + 1)), vt_nested(31, (int (*)[3])(z + 1)), vt_once(3, z + 2));
    printf("parameters %d %d %d %d\n", vt_square(4, s), vt_star(4, s), vt_inlines(4, d, s), vt_many(4, 1, 1, 1, 1, 1, 7, g, 2.5f, s));
    printf("functions %d %d\n", vt_callback(4, vt_square, s), vt_variadic(4, s, 42));
    printf("entry %d %d %d %d %d\n", vt_entry_one(4, 0), vt_entry_two(4, 7, 0), vt_entry_inner(4, s), vt_entry_pointer(4, 0), vt_entries());
    const int first = vt_static_pointer(3);
    printf("old %d %d\n", vt_old_style(4, s, 2.5, 4, s), vt_old_effect(3, z, &three));
    printf("static %d %d %d %d %d\n", first, vt_static_pointer(3), vt_static_type(3), vt_static_type(2), vt_static_type(4));
    int counter = 1;
    const int extent = vt_own_extent(&counter, 3);
    const int after = counter;
    const int size = vt_own_size(&counter, 3);
    // The three increments before make its rows 6 wide.
    int six_wide[3][6] = { { 0, 1, 2, 3, 4, 5 }, { 60, 7, 8, 9, 10, 11 }, { 12, 13, 14, 15, 16, 17 } };
    const int cell = vt_own_pointer(&counter, 2, six_wide);
    printf("own %d %d %d %d %d\n", extent, after, size, cell, counter);
    expect("own extents, calls so far", after, 3);
    expect("own size", size, 21 + 6 * 3 * (int)sizeof(int) * 100 + 4 * 100000);
    expect("own pointer", cell, six_wide[1][0] + 6 * (int)sizeof(int) * 100 + 5 * 100000);
    return 0;
}
