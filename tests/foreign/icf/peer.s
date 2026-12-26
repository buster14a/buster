# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

# Reverse the input order so the CIE distances at the matching FDEs differ.
.section .text.odd1,"ax",@progbits
.globl odd1
odd1:
    .cfi_startproc
    test %edi, %edi
    je 1f
    dec %edi
    jmp even1
1:  mov $23, %eax
    ret
    .cfi_endproc

.section .text.even1,"ax",@progbits
.globl even1
even1:
    .cfi_startproc
    test %edi, %edi
    je 1f
    dec %edi
    jmp odd1
1:  mov $19, %eax
    ret
    .cfi_endproc
.section .note.GNU-stack,"",@progbits
