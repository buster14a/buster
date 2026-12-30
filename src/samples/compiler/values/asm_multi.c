// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Multi-instruction integer GNU extended asm templates with early-clobber outputs (#6803).
#include <stdint.h>

unsigned multi_issue_6803(unsigned a, unsigned b)
{
    unsigned out;
    __asm__("movl %1, %0; subl %2, %0" : "=&r"(out) : "r"(a), "r"(b) : "cc");
    return out;
}

unsigned multi_separators_and_imms(unsigned a, unsigned b)
{
    unsigned r1, r2, r3, r4;
    __asm__("movl %1, %0\n\tsubl %2, %0" : "=&r"(r1) : "r"(a), "r"(b) : "cc");
    __asm__("\n\tmovl %[a], %[o]\n\taddl $17, %[o]\n\txorl %[b], %[o]\n"
            : [o] "=&r"(r2)
            : [a] "r"(a), [b] "r"(b)
            : "cc");
    __asm__("; movl %[a], %[o];; addl %[k], %[o]; subl $%c[m], %[o]; "
            : [o] "=&r"(r3)
            : [a] "r"(a), [k] "K"(-19), [m] "N"(123)
            : "cc");
    __asm__("movl %1, %0; shll $3, %0; subl %2, %0; addl %1, %0"
            : "=&r"(r4)
            : "r"(a), "r"(b)
            : "cc");
    return r1 ^ (r2 * 3u) ^ (r3 * 5u) ^ (r4 * 7u);
}

unsigned long multi_64bit_and_ops(unsigned long a, unsigned long b, unsigned long c)
{
    unsigned long r1, r2, r3, r4;
    __asm__("movq %[a], %[o]\n\tsubq %[b], %[o]\n\tandq %[c], %[o]\n\torq $0x55, %[o]"
            : [o] "=&r"(r1)
            : [a] "r"(a), [b] "r"(b), [c] "r"(c)
            : "cc");
    __asm__("movabsq $0x123456789abcdef0, %[o]; xorq %[a], %[o]; addq %[b], %[o]"
            : [o] "=&r"(r2)
            : [a] "r"(a), [b] "r"(b)
            : "cc");
    __asm__("leaq 16(%[a],%[b],4), %[o]; subq %[a], %[o]; imulq $3, %[o], %[o]"
            : [o] "=&r"(r3)
            : [a] "r"(a), [b] "r"(b)
            : "cc");
    __asm__("movq %[a], %[o]; negq %[o]; incq %[o]; notq %[o]; decq %[o]; imulq %[b], %[o]"
            : [o] "=&r"(r4)
            : [a] "r"(a), [b] "r"(b)
            : "cc");
    return r1 ^ r2 ^ r3 ^ r4;
}

unsigned long multi_two_early_outputs(unsigned long a, unsigned long b)
{
    unsigned long sum, diff;
    __asm__("movq %[a], %[s]\n\taddq %[b], %[s]\n\tmovq %[a], %[d]\n\tsubq %[b], %[d]"
            : [s] "=&r"(sum), [d] "=&r"(diff)
            : [a] "r"(a), [b] "r"(b)
            : "cc");
    return (sum * 13u) ^ (diff * 29u) ^ a ^ b;
}

unsigned long multi_modifiers_and_ext(unsigned long a, unsigned long b)
{
    unsigned long r1, r2, r3, r4;
    unsigned char b1 = (unsigned char)a;
    unsigned short w1 = (unsigned short)b;
    __asm__("movq %[a], %[o]; subb %b[b], %b[o]; xorw %w[b], %w[o]"
            : [o] "=&q"(r1)
            : [a] "r"(a), [b] "q"(b)
            : "cc");
    __asm__("movq %[a], %[o]; addl %k[b], %k[o]"
            : [o] "=&r"(r2)
            : [a] "r"(a), [b] "r"(b)
            : "cc");
    __asm__("movzbq %[x], %[o]; movswq %[y], %[t]; addq %[t], %[o]"
            : [o] "=&r"(r3), [t] "=&r"(r4)
            : [x] "q"(b1), [y] "r"(w1)
            : "cc");
    return r1 ^ r2 ^ r3 ^ r4;
}

unsigned long multi_shifts_and_flags(unsigned long a, unsigned long b, unsigned char sh)
{
    unsigned long r1, r2;
    unsigned r3;
    int cf = 0, of = 0, zf = 0, sf = 0, pf = 0;
    __asm__("movq %[a], %[o]; shlq %%cl, %[o]; sarq $2, %[o]; shrq %[o]"
            : [o] "=&r"(r1)
            : [a] "r"(a), "c"(sh)
            : "cc");
    __asm__("movq %[a], %[o]; subq %[b], %[o]"
            : [o] "=&r"(r2), "=@ccc"(cf), "=@cco"(of), "=@ccz"(zf), "=@ccs"(sf), "=@ccp"(pf)
            : [a] "r"(a), [b] "r"(b));
    __asm__("movl %k[a], %[o]; shrl %b[s], %[o]; addl %k[b], %[o]"
            : [o] "=&r"(r3)
            : [a] "r"(a), [b] "r"(b), [s] "c"(sh)
            : "cc");
    return r1 ^ r2 ^ (unsigned long)r3 ^ (unsigned long)(cf + of * 2 + zf * 4 + sf * 8 + pf * 16);
}

unsigned long multi_tied_and_live(unsigned long a, unsigned long b, unsigned long c)
{
    unsigned long live1 = a * 3u + 5u;
    unsigned long live2 = b * 7u + 11u;
    unsigned long live3 = c * 13u + 17u;
    unsigned long live4 = live1 ^ live2;
    unsigned long live5 = live2 + live3;
    unsigned long r1 = a;
    unsigned long r2;
    unsigned long r3;
    __asm__("addq %[b], %[x]; subq %[c], %[x]"
            : [x] "+&r"(r1)
            : [b] "r"(b), [c] "r"(c)
            : "rax", "rcx", "rdx", "rsi", "rdi", "cc");
    __asm__("addq %[b], %[o]; xorq %[c], %[o]"
            : [o] "=&r"(r2)
            : "[o]"(a), [b] "r"(b), [c] "r"(c)
            : "rax", "rcx", "rdx", "r8", "r9", "r10", "r11", "cc");
    __asm__("movq %[a], %[o]; subq %[b], %[o]; addq %[c], %[o]"
            : [o] "=&b"(r3)
            : [a] "a"(a), [b] "d"(b), [c] "S"(c)
            : "r12", "r13", "r14", "r15", "cc");
    return r1 ^ r2 ^ r3 ^ live1 ^ live2 ^ live3 ^ live4 ^ live5;
}

unsigned multi_memory_operands(unsigned a, unsigned b, unsigned* mem_in, unsigned* mem_out)
{
    unsigned r1 = 0;
    unsigned local_m = a ^ 0x5a5a5a5au;
    __asm__("movl %[a], %[o]; subl %[m], %[o]; addl %[lm], %[o]"
            : [o] "=&r"(r1)
            : [a] "r"(a), [m] "m"(*mem_in), [lm] "m"(local_m)
            : "cc");
    __asm__("movl %[a], %[mo]; addl %[b], %[mo]"
            : [mo] "=&m"(*mem_out)
            : [a] "r"(a), [b] "r"(b)
            : "cc", "memory");
    __asm__("movl %[a], %[lm]; subl %[b], %[lm]"
            : [lm] "=&m"(local_m)
            : [a] "r"(a), [b] "r"(b)
            : "cc");
    return r1 ^ local_m ^ *mem_out;
}

typedef struct MultiVolBox MultiVolBox;
struct MultiVolBox
{
    unsigned v;
    volatile unsigned w;
};

unsigned multi_volatile_and_controls(unsigned a, unsigned b, volatile unsigned* vp, unsigned* p)
{
    unsigned vr = 0u;
    unsigned pr = 0u;
    unsigned mr = 0u;
    unsigned unused_v = 0u;
    unsigned unused_p = 0u;
    volatile unsigned vloc = a;
    volatile MultiVolBox vbox = { a ^ 0x11111111u, b ^ 0x22222222u };
    unsigned long addr = 0u;

    __asm__("movl %[m], %[o]; addl %[m], %[o]" : [o] "=&r"(vr) : [m] "m"(*vp) : "cc");
    __asm__("movl %[m], %[o]; addl %[m], %[o]" : [o] "=&r"(pr) : [m] "m"(*p) : "cc");
    __asm__("movl %[m], %[o]; addl %[m], %[o]" : [o] "=&r"(mr) : [m] "m"(vbox.v) : "cc");
    __asm__("movl %[a], %[mo]; movl %[b], %[mo]" : [mo] "=m"(*vp) : [a] "r"(a), [b] "r"(b));
    __asm__ volatile("movl %[a], %[mo]; movl %[b], %[mo]" : [mo] "=m"(*p) : [a] "r"(a), [b] "r"(b));
    __asm__("movl %[a], %[mo]; movl %[b], %[mo]" : [mo] "=m"(vloc) : [a] "r"(a), [b] "r"(b));
    __asm__ volatile("movl %[a], %[o]; subl %[b], %[o]" : [o] "=&r"(unused_v) : [a] "r"(a), [b] "r"(b) : "cc");
    __asm__("movl %[a], %[o]; subl %[b], %[o]" : [o] "=&r"(unused_p) : [a] "r"(a), [b] "r"(b) : "cc");
    __asm__("leaq %[m], %[o]" : [o] "=r"(addr) : [m] "m"(*vp));
    return vr ^ (pr * 3u) ^ (mr * 5u) ^ vloc ^ vbox.w ^ (unsigned)(addr == (unsigned long)(uintptr_t)vp);
}
