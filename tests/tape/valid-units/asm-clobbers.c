// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
long run(long x)
{
    __asm__ volatile("" : "+r"(x) : : "memory", "cc", "rcx", "%xmm0", "r11d");
    return x + 1;
}
