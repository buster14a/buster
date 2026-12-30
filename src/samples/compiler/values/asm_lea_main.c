// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for asm_lea.c (#6802).
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

extern unsigned long lea_issue_6802(unsigned long base, unsigned long index);
extern unsigned long lea_positional_scales(unsigned long b, unsigned long i);
extern unsigned long lea_address_forms(unsigned long b, unsigned long i);
extern unsigned lea_32_forms(unsigned b, unsigned i);
extern unsigned long lea_modifiers(unsigned long b, unsigned long i);
extern unsigned long lea_tied_and_alias(unsigned long b, unsigned long i);
extern unsigned long lea_early_and_clobbers(unsigned long b, unsigned long i);
extern ptrdiff_t lea_memory_operands(int* p, long idx);
extern unsigned long lea_disp_bounds(unsigned long b, unsigned long i);

int main(void)
{
    static const unsigned long vals[] = {
        0ULL, 1ULL, 7ULL, 0x7fffffffULL, 0x80000000ULL, 0xffffffffULL, 0x123456789abcdef0ULL, 0xffffffffffffffffULL,
    };
    int arr[16] = { 0 };
    for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i += 1)
    {
        for (size_t j = 0; j < sizeof(vals) / sizeof(vals[0]); j += 1)
        {
            const unsigned long a = vals[i];
            const unsigned long b = vals[j];
            printf("%016lx %016lx %016lx %08x %016lx %016lx %016lx %016lx\n",
                   lea_issue_6802(a, b),
                   lea_positional_scales(a, b),
                   lea_address_forms(a, b),
                   lea_32_forms((unsigned)a, (unsigned)b),
                   lea_modifiers(a, b),
                   lea_tied_and_alias(a, b),
                   lea_early_and_clobbers(a, b),
                   lea_disp_bounds(a, b));
        }
    }
    for (long k = 0; k < 8; k += 1)
    {
        printf("mem %ld %td\n", k, lea_memory_operands(arr, k));
    }
    return 0;
}
