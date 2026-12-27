# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# The measurement bundle's qualification program (src/buster/tools/ci/zen5-qualify.c): clang assembles it once, the reference and
# the prepared compiler each link the object (link-foreign), and the executable is run. _start sums 1 to 10 and exits
# with status 0 when the sum is 55.
.intel_syntax noprefix
.text
.globl _start
.type _start, @function
_start:
    xor eax, eax
    mov ecx, 10
.Lloop:
    add eax, ecx
    dec ecx
    jnz .Lloop
    xor edi, edi
    cmp eax, 55
    setne dil
    mov eax, 60
    syscall
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
