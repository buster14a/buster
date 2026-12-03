// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef int Integer;
int declared;
void *pointer;
int valid __attribute__((mode(QI)));
_Static_assert(sizeof(valid) == 1, "an ordinary identifier argument still applies");
#ifndef VALID_ONLY
enum { Negative = -2, One = 1 };
#define NEGATIVE_DIMENSION -2
int cast_negative __attribute__((mode((int[-1])declared)));
int cast_enum_bound __attribute__((mode((Integer[Negative])declared)));
int cast_float __attribute__((mode((int[1.2])declared)));
int cast_unknown __attribute__((mode((int[-1])unknown)));
int cast_array __attribute__((mode((Integer[One])declared)));
int cast_pointer __attribute__((mode((int (*)[2])pointer)));
int query_negative __attribute__((mode(sizeof(int[One - 2]))));
int macro_bound __attribute__((mode((int[NEGATIVE_DIMENSION])declared)));
int independent = absent;
#endif
