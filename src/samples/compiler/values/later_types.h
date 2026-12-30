// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What later_types.c completes behind this: the sizes here are those of the types as they are now (C17 6.2.7p4, 6.7.2.3p4).
extern int header_array[];
int header_function();
struct HeaderSelects
{
    char by_array[_Generic(&header_array, int (*)[5]: 1, default: 2)];
    char by_function[_Generic(&header_function, int (*)(int): 3, default: 4)];
};
struct HeaderOpen
{
    int n;
    __typeof__(header_array) x;
};
int header_list(int (*p)[_Generic(&header_array, int (*)[5]: 1, default: 2)]);
int header_open(int (*p)[sizeof(__typeof__(header_array) *) + _Generic(header_function, int (*)(int): 1, default: 2)]);
