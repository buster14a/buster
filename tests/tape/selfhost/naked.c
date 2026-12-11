// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: naked functions, as c_tape_test.c's probes and x86_semantics_test.c's harness are: no prologue, epilogue or
// store of a parameter, the body's asm statements alone (two in one of them, an integer constant's operand in
// another), called directly and through a pointer, one of them variadic. run's value is clang -O0's.

static __attribute__((naked, noinline)) long naked_add(long a __attribute__((unused)), long b __attribute__((unused)))
{
    __asm__("leaq (%rdi,%rsi), %rax\n"
            "retq\n");
}

static __attribute__((naked, noinline)) long naked_narrow(signed char a __attribute__((unused)), unsigned short b __attribute__((unused)), ...)
{
    __asm__("xor %eax, %eax\n"
            "cmp $-127, %edi\n"
            "jne 1f\n"
            "cmp $65282, %esi\n"
            "sete %al\n"
            "1: retq\n");
}

__attribute__((naked)) long naked_global(long x __attribute__((unused)));

long naked_global(long x __attribute__((unused)))
{
    __asm__ volatile("movq %rdi, %rax\n");
    __asm__("leaq (%rax,%rax,2), %rax\n"
            "retq\n");
}

__attribute__((naked)) long naked_scale(long x __attribute__((unused)))
{
    __asm__ volatile("movq %0, %%rax\n"
                     "imulq %%rdi, %%rax\n"
                     "retq\n"
                     :
                     : "i"(42)
                     : "memory");
}

long run(long x)
{
    long (*volatile through)(long, long) = naked_add;
    return naked_add(x, 5) * 7 + through(x, -3) + naked_narrow(-127, 65282) * 1000 + naked_narrow(-127, 1) * 10000 + naked_global(x) * 100000 +
           naked_scale(x) * 1000000;
}
