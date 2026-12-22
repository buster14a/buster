// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of generic_const.c; the values suite builds this with clang.
#include <stdio.h>

extern int gc_enum[3], gc_size[5], gc_aligned_size, gc_int[6];
extern char gc_aligned;
extern long gc_long;
extern double gc_double[5];
extern float gc_float;
extern int* gc_ptr[4];
extern int gc_deep_size[3];
extern int gc_qualified[5];
extern int* gc_deep_ptr;
extern int (*gc_call)(int);
extern const char* gc_str;
int gc_case(int v, long w);
int gc_local(long w, int* out);

static void print_ints(const char* name, const int* values, int count)
{
    printf("%s:", name);
    for (int i = 0; i < count; i += 1)
    {
        printf(" %d", values[i]);
    }
    printf("\n");
}

int main(void)
{
    int out[32];
    print_ints("enum", gc_enum, 3);
    print_ints("size", gc_size, 5);
    printf("aligned: %d %d\n", (int)((unsigned long)&gc_aligned % 64), gc_aligned_size);
    print_ints("int", gc_int, 6);
    printf("long: %ld\n", gc_long);
    for (int i = 0; i < 5; i += 1)
    {
        printf("double %d: %a\n", i, gc_double[i]);
    }
    printf("float: %a\n", (double)gc_float);
    for (int i = 0; i < 4; i += 1)
    {
        printf("pointer %d: %d\n", i, *gc_ptr[i]);
    }
    print_ints("qualified", gc_qualified, 5);
    print_ints("deep", gc_deep_size, 3);
    printf("deep pointer: %d\n", *gc_deep_ptr);
    printf("call: %d, string: %s\n", gc_call(9), gc_str);
    printf("case: %d %d %d %d\n", gc_case(3, 0), gc_case(4, 0), gc_case(21, 0), gc_case(1, 0));
    print_ints("local", out, gc_local(1, out));
    return 0;
}
