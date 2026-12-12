// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Section directives in a template on the tape path (#4247): the template's other-section bytes go to the named
// section, the code stays, and references between them (numeric labels, an asm goto's labels in data) resolve
// against the sections the object has. `run` checks each shape's value and returns x + 200.
typedef int int32_t;
typedef unsigned long uintptr_t;

static long rodata_value(long x)
{
    const unsigned *value;
    __asm__(".pushsection .rodata.tape_test,\"a\"\n\t.p2align 2\n1:\n\t.long 0x12345678\n\t.popsection\n\tleaq 1b(%%rip), %0" : "=r"(value));
    return x + *value;
}

static long rodata_previous(long x)
{
    const unsigned char *value;
    __asm__(".section .rodata.tape_prev\n.Lprev%=:\n\t.byte 43\n\t.previous\n\tleaq .Lprev%=(%%rip), %0" : "=r"(value));
    return x + *value;
}

static long data_value(long x)
{
    unsigned char *value;
    __asm__(".pushsection .data.tape_data,\"aw\"\n1:\n\t.byte 9\n\t.popsection\n\tleaq 1b(%%rip), %0" : "=r"(value));
    long before = *value;
    *value = 10;
    return x + before * 100 + *value;
}

static long bss_value(long x)
{
    unsigned char *value;
    __asm__(".pushsection .bss.tape_bss,\"aw\",@nobits\n1:\n\t.zero 8\n\t.popsection\n\tleaq 1b(%%rip), %0" : "=r"(value));
    long before = value[0] + value[7];
    value[0] = 7;
    return x + before * 100 + value[0];
}

static long goto_table(long n)
{
    const uintptr_t *table;
    __asm__ goto("leaq 2f(%%rip), %0\n\tcmpl $3, %k1\n\tje %l[yes]\n\tjmp 3f\n\t.pushsection __jump_table, \"aw\"\n\t.balign 8\n2:\n\t.quad 1f, %l[yes]\n\t.long 1f - ., %l[yes] - .\n\t.popsection\n1:\n3:" : "=&r"(table) : "r"((int)n) : "cc" : yes);
    return -1;
yes:
    {
        const long first_low = (long)(int32_t)(table[2] & 0xffffffffL);
        const long second_low = (long)(int32_t)(table[2] >> 32);
        long ok = table[0] != table[1];
        ok = ok && first_low == (long)((char *)table[0] - (char *)table - 16);
        ok = ok && second_low == (long)((char *)table[1] - (char *)table - 20);
        return ok * 100 + (n & 3);
    }
}

long run(long x)
{
    if (rodata_value(x) != x + 305419896L) return -1;
    if (rodata_previous(x) != x + 43) return -2;
    if (data_value(x) != x + 910) return -3;
    if (bss_value(x) != x + 7) return -4;
    if (goto_table(3) != 103) return -5;
    if (goto_table(0) != -1) return -6;
    return x + 200;
}
