// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pointers to functions as arguments, for every way to declare a parameter that is one (#5524). C17 6.7.6.3p8 makes a
// parameter of function type a pointer, so `int g(int)` takes all 64 bits of its argument. The optimizing path passed the low
// 32, which are enough only while functions lie below 4 GiB; high_fn_arg_main.c gives it one that lies higher. Each function
// is called directly and through a pointer that a function, or a member that points to one, returned.

typedef int HfFn(int);
typedef long HfT;

static int hf_function(int g(int), int x) { return g(x); }
static int hf_unnamed(int (*g)(int), int x) { return g(x) + 1; }
static int hf_parens(int (g)(int), int(x)) { return g(x) + 2; }
static int hf_nested(int ((*g))(int), int((x))) { return g(x) + 3; }
static int hf_typedef(HfFn g, HfFn* h, int x) { return g(x) + h(x) + 4; }
static int hf_array(int (*g[])(int), int x) { return g[1](x) + 5; }
static int hf_long(long unused[static 1], int (*const g)(int), int x) { return (int)unused[0] + g(x) + 6; }
static int hf_of_function(int (*h)(int (int), int), int g(int), int x) { return h(g, x) + 7; }

// The same types, spelled without names.
static int (*hf_get_function(void))(int(int), int) { return hf_function; }
static int (*hf_get_unnamed(void))(int (*)(int), int) { return hf_unnamed; }
static int (*hf_get_parens(void))(int((int)), int) { return hf_parens; }
static int (*hf_get_typedef(void))(HfFn, HfFn*, int) { return hf_typedef; }
static int (*hf_get_array(void))(int (*[])(int), int) { return hf_array; }
static int (*hf_get_long(void))(long[], int (*)(int), int) { return hf_long; }
static int (*hf_get_of_function(void))(int (*)(int(int), int), int(int), int) { return hf_of_function; }

struct HfTable
{
    int (*(*function)(void))(int g(int), int);
    int (*(*unnamed)(void))(int (*)(int), int);
    int (*(*parens)(void))(int (g)(int), int (x));
    int (*(*of_function)(void))(int (*h)(int (int), int), int g(int), int);
    int (*(*array)(void))(int (*g[2])(int), int);
};

static const struct HfTable hf_table = { hf_get_function, hf_get_unnamed, hf_get_parens, hf_get_of_function, hf_get_array };

// A parameter named in parentheses is no pointer, though `int (HfT)` is a function that takes one.
static int hf_scalars(int (a), long (*(b)), short ((c))) { return a + (int)*b + c; }
static int (*hf_get_scalars(void))(int (a), long (*), short) { return hf_scalars; }
static int hf_takes_long(int g(HfT), int x) { int hf_block(int (HfT), int); return hf_block(g, x); }
int hf_block(int g(HfT), int x) { return g((HfT)x + (1L << 40)); }

unsigned hf_values(int* out, int (*high)(int), int (*high_long)(long), int x)
{
    int (*both[2])(int) = { high, high };
    long one[1] = { 100 };
    unsigned n = 0u;
    out[n++] = hf_function(high, x);
    out[n++] = hf_unnamed(high, x);
    out[n++] = hf_parens(high, x);
    out[n++] = hf_nested(high, x);
    out[n++] = hf_typedef(high, high, x);
    out[n++] = hf_array(both, x);
    out[n++] = hf_long(one, high, x);
    out[n++] = hf_of_function(hf_function, high, x);
    out[n++] = hf_get_function()(high, x);
    out[n++] = hf_get_unnamed()(high, x);
    out[n++] = hf_get_parens()(high, x);
    out[n++] = hf_get_typedef()(high, high, x);
    out[n++] = hf_get_array()(both, x);
    out[n++] = hf_get_long()(one, high, x);
    out[n++] = hf_get_of_function()(hf_function, high, x);
    out[n++] = hf_table.function()(high, x);
    out[n++] = hf_table.unnamed()(high, x);
    out[n++] = hf_table.parens()(high, x);
    out[n++] = hf_table.of_function()(hf_function, high, x);
    out[n++] = hf_table.array()(both, x);
    out[n++] = hf_scalars(x, one, (short)x);
    out[n++] = hf_get_scalars()(x, one, (short)x);
    out[n++] = hf_takes_long(high_long, x);
    return n;
}
