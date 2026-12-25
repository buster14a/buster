// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the size and a hash of every string of long_tokens.c and what its long names stand for; the values suite builds
// this with clang.

#include <stdio.h>

struct lt_string
{
    const void* text;
    unsigned long size;
};

extern const struct lt_string lt_strings[];
extern const unsigned long lt_count;
int lt_names(int i);

int main(void)
{
    for (int i = 0; lt_names(i) != -1; i += 1)
    {
        printf("name %d: %d\n", i, lt_names(i));
    }
    for (unsigned long i = 0; i < lt_count; i += 1)
    {
        const unsigned char* const bytes = lt_strings[i].text;
        unsigned long hash = 14695981039346656037ul;
        for (unsigned long k = 0; k < lt_strings[i].size; k += 1)
        {
            hash = (hash ^ bytes[k]) * 1099511628211ul;
        }
        printf("string %lu: %lu bytes, %016lx\n", i, lt_strings[i].size, hash);
    }
    return 0;
}
