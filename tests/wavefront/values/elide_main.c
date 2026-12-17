// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdint.h>
#include <stdio.h>

uint64_t ev_globals(void);
uint64_t ev_locals(int32_t s);

int main(void)
{
    const uint64_t g = ev_globals();
    const uint64_t a = ev_locals(5);
    const uint64_t b = ev_locals(-300);
    const uint64_t c = ev_locals(5);
    printf("%llx %llx %llx %llx\n", (unsigned long long)g, (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
    return 0;
}
