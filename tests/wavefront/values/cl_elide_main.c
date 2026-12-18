// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdint.h>
#include <stdio.h>

uint32_t cl_globals(uint64_t* out);
uint32_t cl_locals(int32_t s, uint64_t* out);

int main(void)
{
    uint64_t out[96];
    const uint32_t ng = cl_globals(out);
    for (uint32_t i = 0u; i + 1u < ng; i += 2u)
    {
        printf("global case %u: %llu bytes, hash %llx\n", i / 2u, (unsigned long long)out[i], (unsigned long long)out[i + 1u]);
    }
    const int32_t seeds[2] = { 5, -300 };
    for (uint32_t si = 0u; si < 2u; si += 1u)
    {
        const uint32_t n = cl_locals(seeds[si], out);
        for (uint32_t i = 0u; i + 1u < n; i += 2u)
        {
            printf("local %d case %u: %llu bytes, hash %llx\n", (int)seeds[si], i / 2u, (unsigned long long)out[i], (unsigned long long)out[i + 1u]);
        }
    }
    return 0;
}
