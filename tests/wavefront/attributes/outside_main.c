// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Defines what outside.c names and calls out_has_*, and prints its values.
#include <stdio.h>

int out_has_object = 11;
int out_has_late = 80;
short out_has_array[4] = { 1, 20, 300, 4000 };
struct { char c; double d; long l[3]; } out_has_struct = { 7, 0.5, { 100, 200, 300 } };

int out_has_plain(int x)
{
    return x + 10;
}

__attribute__((visibility("hidden"))) int out_has_hidden(int x)
{
    return x + 20;
}

__attribute__((visibility("protected"))) int out_has_protected(int x)
{
    return x + 60;
}

int out_has_inline(int x)
{
    return x + 40;
}

int out_has_function(int x)
{
    return x + 30;
}

int out_has_pragma(int x)
{
    return x + 50;
}

void out_run(void (*emit)(const char* what, long value));

static void emit(const char* what, long value)
{
    printf("%s %ld\n", what, value);
}

int main(void)
{
    out_run(emit);
    return 0;
}
