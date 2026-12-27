// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdint.h>
#include <stdio.h>

uint32_t se_globals(uint64_t* out);
uint32_t se_static_locals(uint64_t* out);
uint32_t se_locals(int32_t s, uint64_t* out);

static void se_print(const char* name, const uint64_t* out, uint32_t n)
{
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        printf("%s %u: %llx\n", name, i, (unsigned long long)out[i]);
    }
}

int main(void)
{
    uint64_t out[128];
    se_print("globals", out, se_globals(out));
    se_print("static locals", out, se_static_locals(out));
    se_print("locals 5", out, se_locals(5, out));
    se_print("locals -300", out, se_locals(-300, out));
    return 0;
}
