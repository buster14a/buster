// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of deep_operand.c, and has two of the helpers its code calls; the values suite builds this with clang.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void do_run(void);

void do_report(const char* text, double value, double object)
{
    printf("%s = %a, %a\n", text, value, object);
}

// The conversions of a double and a float to __int128, in place of libgcc's: the same values for what fits, and then a
// write to every other general-purpose register that the System V ABI lets a callee change. libgcc's own leave some of
// them alone, so a caller that forgot to save one would pass by chance.
__int128 __fixdfti(double x)
{
    uint64_t bits;
    memcpy(&bits, &x, sizeof(bits));
    const int exponent = (int)((bits >> 52) & 0x7ffu) - 1075;
    const unsigned __int128 fraction = (bits & 0xfffffffffffffu) | 0x10000000000000u;
    const unsigned __int128 magnitude = exponent < -52 ? 0u : (exponent < 0 ? fraction >> -exponent : fraction << exponent);
    const __int128 result = (bits >> 63) != 0u ? -(__int128)magnitude : (__int128)magnitude;
    __asm__ volatile("movq $-1, %%rcx\n\tmovq $-1, %%rsi\n\tmovq $-1, %%rdi\n\tmovq $-1, %%r8\n\t"
                     "movq $-1, %%r9\n\tmovq $-1, %%r10\n\tmovq $-1, %%r11"
                     :
                     :
                     : "rcx", "rsi", "rdi", "r8", "r9", "r10", "r11");
    return result;
}

__int128 __fixsfti(float x)
{
    return __fixdfti(x);
}

int main(void)
{
    do_run();
    return 0;
}
