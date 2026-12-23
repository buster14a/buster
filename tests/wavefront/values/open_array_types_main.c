// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for open_array_types.c (#5851): prints every value.

#include <stdint.h>
#include <stdio.h>

uint32_t ot_values(int64_t* out);

int main(void)
{
    int64_t out[64];
    const uint32_t count = ot_values(out);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        printf("%u: %lld\n", i, (long long)out[i]);
    }
    return 0;
}
