// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdint.h>
#include <stdio.h>

uint64_t ev_globals(void);
uint64_t ev_locals(int32_t s);
uint32_t ev_designators(int32_t s, uint64_t* out);
uint32_t ev_unsized_locals(int32_t s, uint64_t* out);

int main(void)
{
    const uint64_t g = ev_globals();
    const uint64_t a = ev_locals(5);
    const uint64_t b = ev_locals(-300);
    const uint64_t c = ev_locals(5);
    printf("%llx %llx %llx %llx\n", (unsigned long long)g, (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
    const int32_t seeds[2] = { 5, -300 };
    for (uint32_t si = 0u; si < 2u; si += 1u)
    {
        uint64_t out[128];
        const uint32_t nd = ev_designators(seeds[si], out);
        for (uint32_t i = 0u; i + 1u < nd; i += 2u)
        {
            printf("designators %d case %u: %llu bytes, hash %llx\n", (int)seeds[si], i / 2u, (unsigned long long)out[i], (unsigned long long)out[i + 1u]);
        }
        const uint32_t n = ev_unsized_locals(seeds[si], out);
        for (uint32_t i = 0u; i + 1u < n; i += 2u)
        {
            printf("unsized %d case %u: %llu bytes, hash %llx\n", (int)seeds[si], i / 2u, (unsigned long long)out[i], (unsigned long long)out[i + 1u]);
        }
    }
    return 0;
}
