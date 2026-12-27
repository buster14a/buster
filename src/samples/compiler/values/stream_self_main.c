// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for stream_self.c (#6178): prints every value.

#include <stdint.h>
#include <stdio.h>

uint32_t ss_values(int64_t* out);

int main(void)
{
    int64_t out[64];
    const uint32_t count = ss_values(out);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        printf("%u: %lld\n", i, (long long)out[i]);
    }
    return 0;
}
