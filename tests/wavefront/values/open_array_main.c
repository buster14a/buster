// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for open_array.c (#5851): prints every value.

#include <stdint.h>
#include <stdio.h>

uint32_t oa_small(int64_t* out);
uint32_t oa_long(int64_t* out);

int main(void)
{
    int64_t out[256];
    const uint32_t small_count = oa_small(out);
    for (uint32_t i = 0u; i < small_count; i += 1u)
    {
        printf("small %u: %lld\n", i, (long long)out[i]);
    }
    const uint32_t long_count = oa_long(out);
    for (uint32_t i = 0u; i < long_count; i += 1u)
    {
        printf("long %u: %lld\n", i, (long long)out[i]);
    }
    return 0;
}
