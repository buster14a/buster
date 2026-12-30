// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for asm_multi.c (#6803).
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

extern unsigned multi_issue_6803(unsigned a, unsigned b);
extern unsigned multi_separators_and_imms(unsigned a, unsigned b);
extern unsigned long multi_64bit_and_ops(unsigned long a, unsigned long b, unsigned long c);
extern unsigned long multi_two_early_outputs(unsigned long a, unsigned long b);
extern unsigned long multi_modifiers_and_ext(unsigned long a, unsigned long b);
extern unsigned long multi_shifts_and_flags(unsigned long a, unsigned long b, unsigned char sh);
extern unsigned long multi_tied_and_live(unsigned long a, unsigned long b, unsigned long c);
extern unsigned multi_memory_operands(unsigned a, unsigned b, unsigned* mem_in, unsigned* mem_out);
extern unsigned multi_volatile_and_controls(unsigned a, unsigned b, volatile unsigned* vp, unsigned* p);

int main(void)
{
    static const unsigned long vals[] = {
        0ULL, 1ULL, 0x7fULL, 0x80ULL, 0x7fffffffULL, 0x80000000ULL, 0xffffffffULL, 0x8000000000000000ULL, 0x123456789abcdef0ULL,
        0xffffffffffffffffULL,
    };
    const size_t n = sizeof(vals) / sizeof(vals[0]);
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t j = 0; j < n; j += 1)
        {
            const unsigned long a = vals[i];
            const unsigned long b = vals[j];
            const unsigned long c = vals[(i + j) % n];
            unsigned mi = (unsigned)(c ^ 0x13579bdfu);
            unsigned mo = 0u;
            volatile unsigned vo = (unsigned)(a ^ 0x2468ace0u);
            unsigned po = (unsigned)(b ^ 0x10203040u);
            const unsigned mr = multi_memory_operands((unsigned)a, (unsigned)b, &mi, &mo);
            const unsigned vc = multi_volatile_and_controls((unsigned)a, (unsigned)b, &vo, &po);
            printf("%08x %08x %016lx %016lx %016lx %016lx %016lx %08x %08x %08x %08x %08x\n",
                   multi_issue_6803((unsigned)a, (unsigned)b),
                   multi_separators_and_imms((unsigned)a, (unsigned)b),
                   multi_64bit_and_ops(a, b, c),
                   multi_two_early_outputs(a, b),
                   multi_modifiers_and_ext(a, b),
                   multi_shifts_and_flags(a, b, (unsigned char)(i * 7u + j)),
                   multi_tied_and_live(a, b, c),
                   mr,
                   mo,
                   vc,
                   (unsigned)vo,
                   po);
        }
    }
    return 0;
}
