// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for the over-aligned result fixture (#6043). It calls the caller side at stack depths 16 bytes
// apart, so that every alignment is asked for at a stack pointer that has it and at ones that don't.

#include "aligned_results.h"

static void ar_at_depth(int n)
{
    volatile char below[n * 16 + 16];
    below[0] = (char)n;
    ar_report(below[0]);
}

int main(void)
{
    for (int n = 0; n < 8; n += 1)
    {
        ar_at_depth(n);
    }
    return 0;
}
