// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// checked_call(function, x) calls FUNCTION with a canary in each callee-saved register and prints the ones that come back
// changed. cc_call is an assembly function of its own and not inline assembly, so for the compiler it is an ordinary call:
// every caller-saved register is clobbered, the stack is aligned and no red zone is live across it.
#include <stdio.h>

long cc_call(int (*function)(int), int x, const long* canaries, long* after) __asm__("cc_call");

// Its caller's six registers and AFTER are seven words, which align the stack for the call.
__asm__(".pushsection .text\n"
        ".type cc_call, @function\n"
        "cc_call:\n"
        "    pushq %rbx\n"
        "    pushq %rbp\n"
        "    pushq %r12\n"
        "    pushq %r13\n"
        "    pushq %r14\n"
        "    pushq %r15\n"
        "    pushq %rcx\n"
        "    movq %rdi, %rax\n"
        "    movl %esi, %edi\n"
        "    movq 0(%rdx), %rbx\n"
        "    movq 8(%rdx), %rbp\n"
        "    movq 16(%rdx), %r12\n"
        "    movq 24(%rdx), %r13\n"
        "    movq 32(%rdx), %r14\n"
        "    movq 40(%rdx), %r15\n"
        "    callq *%rax\n"
        "    popq %rcx\n"
        "    movq %rbx, 0(%rcx)\n"
        "    movq %rbp, 8(%rcx)\n"
        "    movq %r12, 16(%rcx)\n"
        "    movq %r13, 24(%rcx)\n"
        "    movq %r14, 32(%rcx)\n"
        "    movq %r15, 40(%rcx)\n"
        "    popq %r15\n"
        "    popq %r14\n"
        "    popq %r13\n"
        "    popq %r12\n"
        "    popq %rbp\n"
        "    popq %rbx\n"
        "    retq\n"
        ".size cc_call, .-cc_call\n"
        ".popsection\n");

static int checked_call(int (*function)(int), int x)
{
    static const char* const names[6] = {"rbx", "rbp", "r12", "r13", "r14", "r15"};
    static const long canaries[6] = {0x1357, 0x2468, 0x369c, 0x48c0, 0x5af0, 0x6b1d};
    long after[6] = {0};
    const long result = cc_call(function, x, canaries, after);
    for (int i = 0; i < 6; i += 1)
    {
        if (after[i] != canaries[i])
        {
            printf("%s changed for %d\n", names[i], x);
        }
    }
    return (int)result;
}
