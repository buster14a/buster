// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Named and positional register and memory operands in GNU extended asm LEA templates (#6802).
#include <stddef.h>
#include <stdint.h>

unsigned long lea_issue_6802(unsigned long base, unsigned long index)
{
    unsigned long result;
    __asm__("leaq 24(%[base],%[index],8), %[result]"
            : [result] "=r"(result)
            : [base] "r"(base), [index] "r"(index));
    return result;
}

unsigned long lea_positional_scales(unsigned long b, unsigned long i)
{
    unsigned long r1, r2, r4, r8;
    __asm__("leaq (%1,%2,1), %0" : "=r"(r1) : "r"(b), "r"(i));
    __asm__("leaq 7(%1,%2,2), %0" : "=r"(r2) : "r"(b), "r"(i));
    __asm__("leaq -16(%1,%2,4), %0" : "=r"(r4) : "r"(b), "r"(i));
    __asm__("leaq 0x100(%1,%2,8), %0" : "=r"(r8) : "r"(b), "r"(i));
    return r1 ^ (r2 * 3u) ^ (r4 * 5u) ^ (r8 * 7u);
}

unsigned long lea_address_forms(unsigned long b, unsigned long i)
{
    unsigned long a, c, d, e, f, g;
    __asm__("leaq (%[b],%[i]), %[o]" : [o] "=r"(a) : [b] "r"(b), [i] "r"(i));
    __asm__("leaq 32(%[b]), %[o]" : [o] "=r"(c) : [b] "r"(b));
    __asm__("leaq -128(,%[i],4), %[o]" : [o] "=r"(d) : [i] "r"(i));
    __asm__("leaq 8(,%[i]), %[o]" : [o] "=r"(e) : [i] "r"(i));
    __asm__("leaq 42, %[o]" : [o] "=r"(f));
    __asm__("lea %c[d](%[b],%[i],4), %[o]" : [o] "=r"(g) : [b] "r"(b), [i] "r"(i), [d] "i"(-24));
    return a ^ c ^ d ^ e ^ f ^ g;
}

unsigned lea_32_forms(unsigned b, unsigned i)
{
    unsigned a, c, d, e;
    __asm__("leal 4(%[b],%[i],2), %[o]" : [o] "=r"(a) : [b] "r"(b), [i] "r"(i));
    __asm__("lea -12(%[b],%[i],4), %[o]" : [o] "=r"(c) : [b] "r"(b), [i] "r"(i));
    __asm__("leal 20(%q[b],%q[i],8), %[o]" : [o] "=r"(d) : [b] "r"(b), [i] "r"(i));
    __asm__("leal 100(,%[i],2), %[o]" : [o] "=r"(e) : [i] "r"(i));
    return a ^ (c * 3u) ^ (d * 5u) ^ (e * 7u);
}

unsigned long lea_modifiers(unsigned long b, unsigned long i)
{
    unsigned long r_kaddr = 0, r_kdst = 0xdeadbeefcafebabeULL, r_wdst = 0x1122334455667788ULL;
    __asm__("leaq 4(%k[b],%k[i],2), %[r]" : [r] "=r"(r_kaddr) : [b] "r"(b), [i] "r"(i));
    __asm__("leal 4(%[b],%[i],2), %k[r]" : [r] "+r"(r_kdst) : [b] "r"(b), [i] "r"(i));
    __asm__("leaw 4(%[b],%[i],2), %w[r]" : [r] "+r"(r_wdst) : [b] "r"(b), [i] "r"(i));
    return r_kaddr ^ r_kdst ^ r_wdst;
}

unsigned long lea_tied_and_alias(unsigned long b, unsigned long i)
{
    unsigned long x = b;
    unsigned long y = i;
    unsigned long r1, r2, r3;
    __asm__("leaq 8(%[x],%[i],4), %[x]" : [x] "+r"(x) : [i] "r"(i));
    __asm__("leaq 12(%[r],%[i],2), %[r]" : [r] "=r"(r1) : "[r]"(b), [i] "r"(i));
    __asm__("leaq (%[y],%[y],8), %[y]" : [y] "+r"(y));
    __asm__("leaq 16(%[b],%[b],4), %[b]" : [b] "=r"(r2) : "0"(b));
    __asm__("leaq -4(%1,%2,2), %0" : "=a"(r3) : "a"(b), "d"(i));
    return x ^ y ^ r1 ^ r2 ^ r3;
}

unsigned long lea_early_and_clobbers(unsigned long b, unsigned long i)
{
    unsigned long r1, r2, r3;
    unsigned long live1 = b * 3u + 1u;
    unsigned long live2 = i * 5u + 2u;
    unsigned long live3 = live1 ^ live2;
    unsigned long live4 = live1 + live2;
    unsigned long live5 = live3 * 7u;
    __asm__("leaq 24(%[b],%[i],8), %[r]"
            : [r] "=&r"(r1)
            : [b] "r"(b), [i] "r"(i)
            : "rax", "rcx", "rdx", "rsi", "rdi", "cc");
    __asm__("leaq -32(%[b],%[i],4), %[r]"
            : [r] "=&r"(r2)
            : [b] "r"(b), [i] "r"(i)
            : "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory");
    __asm__ volatile("leaq 40(%[b],%[i],2), %[r]"
                     : [r] "=&b"(r3)
                     : [b] "S"(b), [i] "D"(i)
                     : "rax", "r12", "r13", "r14", "r15", "cc");
    return r1 ^ r2 ^ r3 ^ live1 ^ live2 ^ live3 ^ live4 ^ live5;
}

ptrdiff_t lea_memory_operands(int* p, long idx)
{
    int* q1;
    int* q2;
    unsigned low32;
    __asm__("leaq %[m], %[r]" : [r] "=r"(q1) : [m] "m"(p[idx]));
    __asm__("leaq %[m], %[r]" : [r] "=r"(q2) : [m] "m"(*p));
    __asm__("leal %[m], %[r]" : [r] "=r"(low32) : [m] "m"(p[1]));
    const unsigned want32 = (unsigned)(uintptr_t)(p + 1);
    return (q1 - q2) + (ptrdiff_t)(low32 == want32);
}

unsigned long lea_disp_bounds(unsigned long b, unsigned long i)
{
    unsigned long r1, r2;
    __asm__("leaq 2147483647(%[b],%[i],1), %[r]" : [r] "=r"(r1) : [b] "r"(b), [i] "r"(i));
    __asm__("leaq -2147483648(%[b],%[i],1), %[r]" : [r] "=r"(r2) : [b] "r"(b), [i] "r"(i));
    return r1 ^ r2;
}
