// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#pragma once

#define FA_ALIGN(n) __attribute__((aligned(n)))

typedef struct FaRow FaRow;
struct FaRow
{
    const char* name;
    int (*fn)(int);
    // `__alignof__` of the function, and what the program checks its address against.
    unsigned int align;
};

extern const FaRow fa_rows[];
extern const unsigned int fa_row_count;

// The first of a batch's units raises this one's alignment and the second does not (the attributes suite).
int fa_shared(int x) FA_ALIGN(32);
