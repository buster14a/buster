// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU C's `c ?: b` in static initializers that are floating or an address (#6101), which were refused, or stored a null pointer
// for `0 ?: function`: at file scope, in a function, in arrays, members and compound literals. omitted_init_main.c prints the
// values. The integer constants with it are in case_conditional.c.

typedef struct
{
    int a;
    int b;
} OiPair;

int oi_object = 7;
int oi_array[8] = {1, 2, 3, 4, 5, 6, 7, 8};
OiPair oi_pair = {10, 11};

int oi_twice(int x)
{
    return x * 2;
}

int oi_thrice(int x)
{
    return x * 3;
}

double oi_doubles[] = {
    0 ?: 2.5,
    1.5 ?: 2,
    -0.0 ?: 3.5,
    0.0 ?: 0 ?: 4.25,
    1.0 - 1.0 ?: 2.5 * 2,
    (0 ?: 2.5) * 3 + (0.5 ?: 1),
    1 ? 0 ?: 2.5 : 9.0,
    0 ? 1.0 : 0.0 ?: 6.5,
    -(0 ?: 2.5),
    0.1f ?: 1,
    1 < 2.0 ?: 9.5,
    1u ?: -1,
    0 ?: -1 ?: 1u,
    (int)0.5 ?: 1.5,
};

float oi_floats[] = {
    16777217 ?: 1.0,
    0.1 ?: 1,
};

long double oi_long_doubles[] = {
    0.1L ?: 1,
    0 ?: 0.1L,
};

int oi_ints[] = {
    0.0 ?: 7,
    2.75 ?: 1,
    (int)(2.5 ?: 1) * (0 ?: 3),
    0 ?: 2.75,
    (3 ?: 1.5) / 2 * 2,
    &oi_array[3] - &oi_array[1] ?: 9,
    &oi_array[1] - &oi_array[1] ?: 9,
};

long oi_longs[] = {
    0.0 ?: 5000000000,
};

_Bool oi_bools[] = {
    0.0 ?: 0.25,
    0 ?: 0.0,
};

int* oi_pointers[] = {
    0 ?: &oi_object,
    &oi_object ?: 0,
    oi_array ?: &oi_object,
    (int*)0 ?: oi_array + 2,
    0 ?: &oi_pair.b,
    &oi_pair.b ?: &oi_pair.a,
    (0 ?: oi_array) + 1,
    0 ?: (0 ?: &oi_array[1]),
    &oi_array[0 ?: 2],
    oi_array + (0 ?: 3),
    &oi_array[1] ?: &oi_array[2] ?: &oi_array[3],
    0 ? &oi_object : 0 ?: 1 ? &oi_array[3] : 0,
    (int*)((long)0 ?: (long)&oi_array[2]),
};

const char* oi_strings[] = {
    0 ?: "abc",
    "def" ?: "abc",
    (0 ?: "abc") + 1,
    0 ?: 0 ?: "xyz" + 1,
    1 ? 0 ?: "abc" : "no",
    &"hello"[1] ?: 0,
};

int (*oi_functions[])(int) = {
    0 ?: oi_twice,
    oi_twice ?: 0,
    &oi_twice ?: oi_thrice,
    0 ?: &oi_thrice,
};

// One object each, a braced one, members with designators, a thread-local object and a compound literal.
double oi_alone = 0 ?: 1.25;
double oi_braced = {0.0 ?: 1.75};
int* oi_pointer = 0 ?: &oi_array[4];
int (*oi_function)(int) = 0 ?: oi_twice;
struct { char c; double d; int* p; float f[2]; } oi_members = {.d = 0 ?: 0.5, .p = 0 ?: oi_array + 5, .f = {[1] = 0 ?: 3.5f}};
_Thread_local double oi_thread = 0 ?: 8.5;
double* oi_literal = (double[]){0 ?: 9.5, 2.5 ?: 1};

double oi_statics(int i)
{
    static double number = 0 ?: 0.375;
    static int* pointer = 0 ?: &oi_array[6];
    static int (*function)(int) = 0 ?: oi_thrice;
    double local = 0 ?: 0.625;
    int* address = 0 ?: &oi_array[7];
    return i == 0 ? number : i == 1 ? *pointer : i == 2 ? function(5) : i == 3 ? local : *address;
}

// An address behind 63 levels of parentheses or conditional operators, and more, was read as a null pointer.
#define OR_7(x) (0 ?: (0 ?: (0 ?: (0 ?: (0 ?: (0 ?: (0 ?: x)))))))
#define OR_21(x) OR_7(OR_7(OR_7(x)))
#define ELSE_7(x) 0 ? 0 : 0 ? 0 : 0 ? 0 : 0 ? 0 : 0 ? 0 : 0 ? 0 : 0 ? 0 : x
#define ELSE_21(x) ELSE_7(ELSE_7(ELSE_7(x)))
int* oi_deep_or = OR_21(OR_21(OR_21(oi_array)));
int* oi_deep_else = ELSE_21(ELSE_21(ELSE_21(oi_array)));
double oi_deep_double = OR_21(OR_21(OR_21(2.5)));

// The same without parentheses, and with several operands waiting at each level.
#define FLAT_7(x) 0.0 ?: 0.0 ?: 0.0 ?: 0.0 ?: 0.0 ?: 0.0 ?: 0.0 ?: x
#define FLAT_21(x) FLAT_7(FLAT_7(FLAT_7(x)))
#define MIXED_7(x) \
    1.0 + (0 ? 2.5 : 0.0 ?: 1.0 + (0 ? 2.5 : 0.0 ?: 1.0 + (0 ? 2.5 : 0.0 ?: 1.0 + (0 ? 2.5 : 0.0 ?: 1.0 + (0 ? 2.5 : 0.0 ?: \
    1.0 + (0 ? 2.5 : 0.0 ?: 1.0 + (0 ? 2.5 : 0.0 ?: x)))))))
#define MIXED_21(x) MIXED_7(MIXED_7(MIXED_7(x)))
double oi_flat_double = FLAT_21(FLAT_21(FLAT_21(2.5)));
double oi_flat_first = 1.5 ?: FLAT_21(FLAT_21(FLAT_21(2.5)));
double oi_flat_else = ELSE_21(ELSE_21(ELSE_21(0.0 ?: 4.5)));
int oi_flat_int = FLAT_21(FLAT_21(FLAT_21(6.5)));
double oi_mixed_double = MIXED_21(MIXED_21(MIXED_21(0.25)));
