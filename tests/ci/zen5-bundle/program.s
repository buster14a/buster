# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# The measurement bundle's qualification program (tools/ci/zen5-qualify.sh): the reference and the prepared compiler
# each assemble it, and the object is linked and run. main sums 1 to 10 and returns 0 when the sum is 55.
.intel_syntax noprefix
.text
.globl main
.type main, @function
main:
    xor eax, eax
    mov ecx, 10
.Lloop:
    add eax, ecx
    dec ecx
    jnz .Lloop
    cmp eax, 55
    setne al
    movzx eax, al
    ret
.size main, .-main
.section .note.GNU-stack,"",@progbits
