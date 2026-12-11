// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A naked function's parameters, which clang's -Wunused-parameter never names (#4252): the body may not name them
// (clang's error), its assembly reads them.
__attribute__((naked)) long naked_parameters(long first, long second)
{
    __asm__("leaq (%rdi,%rsi), %rax\n"
            "retq\n");
}
