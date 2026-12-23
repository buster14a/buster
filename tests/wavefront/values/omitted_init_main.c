// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the objects of omitted_init.c; the values suite builds this with clang.
#include <stdio.h>

extern double oi_doubles[14];
extern float oi_floats[2];
extern long double oi_long_doubles[2];
extern int oi_ints[7];
extern long oi_longs[1];
extern _Bool oi_bools[2];
extern int* oi_pointers[13];
extern const char* oi_strings[6];
extern int (*oi_functions[4])(int);
extern double oi_alone;
extern double oi_braced;
extern int* oi_pointer;
extern int (*oi_function)(int);
extern struct { char c; double d; int* p; float f[2]; } oi_members;
extern _Thread_local double oi_thread;
extern double* oi_literal;
extern int* oi_deep_or;
extern int* oi_deep_else;
extern double oi_deep_double;
extern double oi_flat_double;
extern double oi_flat_first;
extern double oi_flat_else;
extern int oi_flat_int;
extern double oi_mixed_double;
double oi_statics(int i);

#define PRINT(format, array, ...) \
    printf(#array ":"); \
    for (unsigned i = 0; i < sizeof(array) / sizeof(array[0]); i += 1) \
    { \
        printf(" " format, __VA_ARGS__); \
    } \
    printf("\n")

int main(void)
{
    PRINT("%a", oi_doubles, oi_doubles[i]);
    PRINT("%a", oi_floats, oi_floats[i]);
    PRINT("%La", oi_long_doubles, oi_long_doubles[i]);
    PRINT("%d", oi_ints, oi_ints[i]);
    PRINT("%ld", oi_longs, oi_longs[i]);
    PRINT("%d", oi_bools, oi_bools[i]);
    PRINT("%d", oi_pointers, oi_pointers[i] ? *oi_pointers[i] : -1);
    PRINT("%s", oi_strings, oi_strings[i] ? oi_strings[i] : "null");
    PRINT("%d", oi_functions, oi_functions[i] ? oi_functions[i](5) : -1);
    printf("alone: %a %a %d %d\n", oi_alone, oi_braced, oi_pointer ? *oi_pointer : -1, oi_function ? oi_function(5) : -1);
    printf("members: %a %d %a\n", oi_members.d, oi_members.p ? *oi_members.p : -1, (double)oi_members.f[1]);
    printf("thread, literal: %a %a %a\n", oi_thread, oi_literal[0], oi_literal[1]);
    printf("statics: %a %a %a %a %a\n", oi_statics(0), oi_statics(1), oi_statics(2), oi_statics(3), oi_statics(4));
    printf("deep: %d %d %a\n", oi_deep_or ? *oi_deep_or : -1, oi_deep_else ? *oi_deep_else : -1, oi_deep_double);
    printf("flat: %a %a %a %d, mixed: %a\n", oi_flat_double, oi_flat_first, oi_flat_else, oi_flat_int, oi_mixed_double);
    return 0;
}
