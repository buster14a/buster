// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Inline assembly on the tape path (#4247): templates with their operands substituted and assembled by buster's
// assembler, each operand in its constraint's register. A -c of this unit is the path's object (it leaves nothing);
// tools/ci/correctness.tests links and runs it and clang's object of it, and compares what they print.
#include <stdio.h>
#include <stdint.h>

__asm__(".pushsection .rodata.tape_file,\"a\"\n\t.byte 0x41\n\t.popsection\n");

long global_word = 5;
int global_counts[4] = { 1, 2, 3, 4 };

// General registers: named operands, modifiers, an early clobber and a matching input of another width.
static long modifiers(long x)
{
    int low = (int)x;
    long wide = 0;
    unsigned char byte = (unsigned char)x;
    __asm__("movl %[in], %k[out]\n\taddl $3, %k[out]" : [out] "=&r"(wide) : [in] "r"(low));
    long widened;
    __asm__("addq $1, %q0" : "=r"(widened) : "0"(byte));
    short half = (short)x;
    __asm__("addw %w1, %w0" : "+r"(half) : "r"(half));
    unsigned char high = 0x12;
    __asm__("movb %h1, %b0" : "=q"(byte) : "Q"((unsigned)x << 8 | high));
    return wide * 1000 + widened * 100 + half * 10 + byte;
}

// Fixed registers (a b c d S D), a callee-saved one, clobbers of others with values live across.
static long fixed(long x)
{
    long a = x, b = x * 3, c = x + 7, d = x ^ 5, s = x - 1, di = x * x;
    long live1 = x + 11, live2 = x + 13;
    long out;
    __asm__("leaq (%%rax,%%rbx,2), %0\n\taddq %%rcx, %0\n\tsubq %%rdx, %0\n\taddq %%rsi, %0\n\taddq %%rdi, %0"
            : "=&r"(out)
            : "a"(a), "b"(b), "c"(c), "d"(d), "S"(s), "D"(di));
    __asm__ volatile("movq $-1, %%rbx\n\tmovq $-2, %%r12\n\tmovq $-3, %%r15" : : : "rbx", "r12", "r15");
    return out + live1 * 3 + live2;
}

// A register variable: its register, as clang's code gives it.
static long variable(long x)
{
    register long r10 __asm__("r10") = x * 2;
    register long r13 __asm__("r13") = x + 1;
    long out;
    __asm__("leaq (%%r10,%%r13), %0" : "=r"(out) : "r"(r10), "r"(r13));
    return out;
}

// Memory operands: a local, an object through a pointer, a global and an array's element, with with a constant.
static long memory(long x, long* through)
{
    int local = (int)x;
    __asm__("addl $4, %0" : "+m"(local));
    __asm__("addq %1, %0" : "+m"(*through) : "r"(x));
    __asm__("incq %0" : "+m"(global_word));
    __asm__("addl $10, %0" : "+m"(global_counts[x & 3]));
    long read;
    __asm__("movq %1, %0" : "=r"(read) : "m"(global_word));
    return local * 100000 + *through * 1000 + read * 10 + global_counts[x & 3];
}

// Constants: by their letters, printed as clang prints them (their type's bits sign-extended), %c and %n.
static long constants(long x)
{
    long a, b, c;
    __asm__("movq %1, %0" : "=r"(a) : "i"(0xffffffffu));
    __asm__("movq %1, %0" : "=r"(b) : "Z"(0x80000000u));
    __asm__("leaq %c1(%2), %0" : "=r"(c) : "rI"(31), "r"(x));
    int shifted = (int)x;
    __asm__("shll %b1, %0" : "+r"(shifted) : "cI"(3));
    int rotated = (int)x;
    __asm__("shll %b1, %0" : "+r"(rotated) : "cI"(40));
    long negated;
    __asm__("movq $%n1, %0" : "=r"(negated) : "N"(7));
    return a + (b >> 8) + c * 7 + shifted * 11 + rotated * 13 + negated;
}

// Flag outputs into objects of several integer types.
static long flags(long x)
{
    _Bool zero;
    int less;
    long carry;
    __asm__("testq %1, %1" : "=@ccz"(zero) : "r"(x));
    __asm__("cmpq $5, %1" : "=@ccl"(less) : "r"(x));
    __asm__("cmpq $3, %1" : "=@ccb"(carry) : "r"(x));
    return zero * 100 + less * 10 + carry;
}

// Local labels: numbers, and named ones made unique by %=, in a function called twice.
static int clamp(int v)
{
    __asm__("cmpl $10, %0\n\tjle .Lok%=\n\tmovl $10, %0\n.Lok%=:" : "+r"(v) : : "cc");
    return v;
}

static long labels(long x)
{
    int n = (int)(x & 7) + 1, count = 0;
    __asm__("1:\n\taddl $3, %0\n\tdecl %1\n\tjnz 1b" : "+r"(count), "+r"(n) : : "cc");
    return count * 100 + clamp((int)x) + clamp((int)x * 3);
}

// XMM operands: scalar floats and doubles, an early clobber and a matching input.
static long vectors(long x)
{
    double d = (double)x * 0.5, e = (double)x + 0.25;
    __asm__("addsd %1, %0" : "+x"(d) : "x"(e));
    float f = (float)x, g = 2.5f, h;
    __asm__("addss %2, %0" : "=x"(h) : "0"(g), "x"(f));
    double root;
    __asm__("sqrtsd %1, %0" : "=x"(root) : "x"(d * d));
    return (long)(d * 4) * 1000 + (long)(h * 2) * 10 + (long)root;
}

// The x87 stack: t and u, outputs on both, inputs the template pops or leaves.
static long double x87_remainder(long double x, long double y)
{
    unsigned short status;
    do
    {
        __asm__("fprem; fnstsw %%ax" : "+t"(x), "=a"(status) : "u"(y));
    } while (status & 0x400);
    return x;
}

static long x87(long x)
{
    long double v = (long double)x - 2.5L;
    __asm__("fabs" : "+t"(v));
    double scaled;
    __asm__("fscale" : "=t"(scaled) : "0"(1.5), "u"((double)(x & 3)));
    long double one;
    __asm__("fld1" : "=t"(one));
    long long rounded;
    __asm__("fistpll %0" : "=m"(rounded) : "t"(v * 4) : "st");
    long double c, s;
    __asm__("fsincos" : "=t"(c), "=u"(s) : "0"(0.0L));
    long double r = x87_remainder((long double)x + 0.5L, 3.0L);
    return (long)(v * 10) * 100000 + (long)(scaled * 4) * 1000 + (long)one * 100 + rounded * 10 + (long)(c + s) + (long)(r * 2) * 7;
}

// asm goto: labels by name and by number, with and without outputs.
static int sign(int x)
{
    __asm__ goto("testl %0, %0\n\tjz %l[zero]\n\tjs %l2" : : "r"(x) : "cc" : zero, negative);
    return 1;
zero:
    return 0;
negative:
    return -1;
}

static int bumped(int x)
{
    int r;
    __asm__ goto("movl %1, %0\n\taddl $10, %0\n\tcmpl $3, %1\n\tjl %l[small]" : "=&r"(r) : "r"(x) : "cc" : small);
    return r;
small:
    return r * 2;
}

// asm goto under a cleanup (#4247): either way the label stays in the variable's scope, and the cleanup runs
// where the scope is left, on the fallthrough and on the label edge alike.
static unsigned long cleanup_count;
static void cleanup_hit(long *p) { cleanup_count = cleanup_count * 10 + (unsigned long)*p; }

static long cleanup_goto(long x)
{
    const unsigned long before = cleanup_count;
    long total = 0;
    for (long i = 0; i < 2; i++) {
        long parity = (x + i) & 1;
        { long k __attribute__((cleanup(cleanup_hit))) = 2;
          __asm__ goto("testq %0, %0; je %l[in]" : : "r"(parity) : "cc" : in);
          total += 10;
          break;
in:       total += 20; }
    }
    return total * 1000 + (long)(cleanup_count - before);
}

// Section directives (#4247): other-section bytes in their sections, code in .text, references between them.
static long section_rodata(long x)
{
    const unsigned *value;
    __asm__(".pushsection .rodata.tape_test,\"a\"\n\t.p2align 2\n1:\n\t.long 0x12345678\n\t.popsection\n\tleaq 1b(%%rip), %0" : "=r"(value));
    return x + *value;
}

static long section_previous(long x)
{
    const unsigned char *value;
    __asm__(".section .rodata.tape_prev\n.Lprev%=:\n\t.byte 43\n\t.previous\n\tleaq .Lprev%=(%%rip), %0" : "=r"(value));
    return x + *value;
}

static long section_data(long x)
{
    unsigned char *value;
    __asm__(".pushsection .data.tape_data,\"aw\"\n1:\n\t.byte 9\n\t.popsection\n\tleaq 1b(%%rip), %0" : "=r"(value));
    long before = *value;
    *value = 10;
    return x + before * 100 + *value;
}

static long section_bss(long x)
{
    unsigned char *value;
    __asm__(".pushsection .bss.tape_bss,\"aw\",@nobits\n1:\n\t.zero 8\n\t.popsection\n\tleaq 1b(%%rip), %0" : "=r"(value));
    long before = value[0] + value[7];
    value[0] = 7;
    return x + before * 100 + value[0];
}

static long section_goto_table(long n)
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

// Compiler barriers: no code, and their operands as they were.
static long barriers(long x)
{
    long k = x * 3;
    __asm__ volatile("" : : "r"(k) : "memory");
    __asm__("" : "+r"(k));
    long tied;
    __asm__("" : "=r"(tied) : "0"((int)-x));
    unsigned char narrow;
    __asm__("" : "=r"(narrow) : "0"((unsigned char)(x + 200)));
    return k * 1000000 + tied + narrow;
}

// Two outputs naming one object: the later one's value is the object's.
static long aliases(long x)
{
    long first = x, second = x;
    long* p = &first;
    long* q = &second;
    __asm__("movq %2, %0\n\tleaq 1(%2), %1" : "=&a"(first), "=&d"(*p) : "r"(x));
    __asm__("movq %2, %0\n\tleaq 3(%2), %1" : "=&d"(*q), "=&a"(second) : "r"(x));
    int flag = (int)x;
    int* f = &flag;
    __asm__("movl %2, %1\n\tcmpl $0, %2" : "=@ccz"(flag), "=&a"(*f) : "r"((int)x));
    return first * 5 + second * 7 + flag * 13;
}

// Alignment directives: the code is padded where it is placed, and .text is aligned as far as they ask.
static long aligned(long x)
{
    long first, second;
    __asm__ volatile(".byte 0x90\n\t.p2align 6\n1:\n\tleaq 1b(%%rip), %0\n\t.byte 0x90\n\t.balign 16\n2:\n\tleaq 2b(%%rip), %1" : "=&r"(first), "=r"(second));
    return x + ((first & 63) == 0) * 101 + ((second & 15) == 0) * 103;
}

// Dialects' alternatives: AT&T's.
static long dialect(long x)
{
    long r;
    __asm__("{movq %1, %0|mov %0, %1}\n\t{addq $2, %0|add %0, 2}" : "=r"(r) : "r"(x));
    return r;
}

int main(void)
{
    for (long x = -4; x < 12; x += 3)
    {
        long through = x * 7;
        printf("%ld: %ld %ld %ld %ld %ld %ld %ld %ld %ld %d %d %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld\n", x, modifiers(x), fixed(x), variable(x), memory(x, &through), constants(x),
               flags(x), labels(x), vectors(x), x87(x), sign((int)x), bumped((int)x), barriers(x), aliases(x), aligned(x), dialect(x), cleanup_goto(x), section_rodata(x),
               section_previous(x), section_data(x), section_bss(x), section_goto_table(3));
    }
    return 0;
}
