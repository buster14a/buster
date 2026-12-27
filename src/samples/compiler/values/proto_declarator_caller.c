// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The calls of the prototype parameter declarator fixture (#5880, #5881): proto_declarator_callee.c's functions are
// declared with abstract declarators, or with another spelling of a parameter's type, and call back into this file.

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

struct PdPair
{
    double x;
    long n;
};

typedef int T;
typedef int PdFn(int);
typedef int PdRow[3];

int pd_fn_array(int (*[])(int), int);
int pd_fn_array_sized(int, int (*const *)(int));
int pd_fn_table(int (*(*)[2])(int), int);
int pd_pointer_to_function_pointer(int (**)(int), int (*[])(T), int);
int pd_returns_row(int (*(*)(int))[3], int);
int pd_returns_fn(int (*(int))(int), int (*(*)(T))(T), int);
int pd_qualified(int (*volatile)(int), int (int), int (*restrict), int);
int pd_fn_type(int (int), int);
double pd_fn_type_double(double (double), float (*)(float), double);
int pd_fn_type_unnamed_list(int (T), int (*)(int (*)(int), int), int);
int pd_fn_type_void(int (void), void (int*), int);
int pd_fn_type_variadic(int (char*, const char*, ...), char*, float);
int pd_fn_type_noproto(int (), int (*)(), int);
int pd_parens(int, int*, int, const char* const);
int pd_pointer_in_parens(int [], int);
int pd_pointers_in_parens(int **, int *[], int);
int pd_arrays_in_parens(int [3], int ([3]), int [][3], int (*)[3], int);
int pd_arrays(const int [][2][3], int *(*)[2], int (*)[3], int [static 2], int, int [const *]);
int pd_typedefs(PdFn, PdFn*, int (T), int (*[])(int), PdRow, int [][3], PdRow*, int);
int pd_name_hides_typedef(int ((T)), int);
int pd_name_hides_typedef_pointer(int (*), int);
int pd_nested(int (*)(int (int), int (**)(int), int*, int), int (int (int), int), int (*[])(int), int [], int);
int pd_attributes(int __attribute__((unused)), int (*)(int) __attribute__((unused)), int, int);
double pd_narrow(signed char, unsigned char [], short, _Bool, float, long double, long long);
double pd_struct(struct PdPair, struct PdPair (struct PdPair), struct PdPair (*)(struct PdPair), struct PdPair []);
double pd_many(int, float, int (int), float, int (*[])(int), float, int [][3], float, int, float, int [], float, int, float, long,
               float, signed char, float, int (*)(int), double, float (float));
int (*pd_pick(int (int), int (*[])(int), int))(int);
int pd_block(int (*[])(int), int);

static int rows[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };

static int inc(int a)
{
    return a + 1;
}

static int twice(int a)
{
    return a * 2;
}

static double half(double x)
{
    return x / 2;
}

static float quarter(float x)
{
    return x / 4;
}

static int seven(void)
{
    return 7;
}

static void bump_int(int* p)
{
    *p += 3;
}

static int mix(int k, double x, int c)
{
    return (int)(k * x * 4) + c;
}

static int append(char* out, const char* format, ...)
{
    va_list ap;
    va_start(ap, format);
    const int n = vsprintf(out + strlen(out), format, ap);
    va_end(ap);
    return n;
}

static int apply(int (f)(int), int k)
{
    return f(k) + 1;
}

static int apply_all(int f(int), int (*t[])(int), int (a[3]), int k)
{
    return f(k) + t[0](a[1]) + a[2];
}

static int (*choose(int k))(int)
{
    return k ? twice : inc;
}

static int (*row_of(int k))[3]
{
    return &rows[k];
}

static struct PdPair bump(struct PdPair s)
{
    s.x += 0.5;
    s.n += 2;
    return s;
}

void pd_report(void)
{
    int planes[2][2][3] = { { { 1, 2, 3 }, { 4, 5, 6 } }, { { 7, 8, 9 }, { 10, 11, 12 } } };
    int (*table[4])(int) = { inc, twice, inc, 0 };
    int (*pairs[2][2])(int) = { { inc, twice }, { twice, inc } };
    int* pointers[2] = { rows[0], rows[1] };
    char out[64] = "";
    unsigned char uc = 200;
    float x = 2.5f;
    struct PdPair structs[2] = { { 1.25, 7 }, { 2.5, 9 } };
    printf("arrays of functions %d %d %d\n", pd_fn_array(table, 5), pd_fn_array_sized(6, table), pd_fn_table(pairs, 7));
    printf("pointers to functions %d\n", pd_pointer_to_function_pointer(table, table + 1, 8));
    printf("returns %d %d %d\n", pd_returns_row(row_of, 1), pd_returns_fn(choose, choose, 0), pd_returns_fn(choose, choose, 3));
    printf("qualified %d\n", pd_qualified(inc, twice, rows[1], 4));
    printf("function type %d %g %d %d\n", pd_fn_type(twice, 7), pd_fn_type_double(half, quarter, 3), pd_fn_type_unnamed_list(inc, apply, 5),
           pd_fn_type_void(seven, bump_int, 9));
    const int length = pd_fn_type_variadic(append, out, x);
    printf("variadic %d %s noproto %d\n", length, out, pd_fn_type_noproto(mix, mix, 3));
    printf("parens %d %d %d\n", pd_parens(3, rows[1], 5, "ad"), pd_pointer_in_parens(rows[0], 40), pd_pointers_in_parens(pointers, pointers, 3));
    printf("arrays %d %d\n", pd_arrays_in_parens(rows[0], rows[1], rows, rows + 1, 2),
           pd_arrays((const int (*)[2][3])planes, &pointers, rows, rows[0], 3, rows[1]));
    printf("typedefs %d %d %d\n", pd_typedefs(inc, twice, inc, table, rows[0], rows, rows, 4), pd_name_hides_typedef(twice, 21),
           pd_name_hides_typedef_pointer(rows[1], 30));
    printf("nested %d attributes %d\n", pd_nested(apply_all, apply, table, rows[1], 6), pd_attributes(1, twice, 3, 4));
    printf("narrow %g struct %g\n", pd_narrow(-3, &uc, -300, 5, x, 1.5L, 1LL << 33), pd_struct(structs[0], bump, bump, structs));
    printf("many %g\n", pd_many(1, x, inc, x + 1, table, x + 2, rows, x + 3, 5, x + 4, rows[1], x + 5, 7, x + 6, 8L, x + 7, -9, x + 8, twice, 9.5, quarter));
    printf("pick %d %d block %d\n", pd_pick(inc, table, 0)(10), pd_pick(inc, table, 1)(10), pd_block(table, 11));
}
