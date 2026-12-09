# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# #4305's runtime reproducer: exits 1 if the second metadata entry is below the first, as it was when link-foreign
# placed b (64-byte aligned) before a and kept the table in input order.

.section .text.a,"ax",@progbits
.p2align 0
.globl a
.type a,@function
a:
    ret
.size a, .-a
.section meta,"ao",@progbits,.text.a
.globl meta_a
meta_a:
    .quad a

.section .text.b,"ax",@progbits
.p2align 6
.globl b
.type b,@function
b:
    ret
.size b, .-b
.section meta,"ao",@progbits,.text.b,unique,1
.globl meta_b
meta_b:
    .quad b

.section .text.start,"ax",@progbits
.globl _start
.type _start,@function
_start:
    lea __start_meta(%rip),%rax
    mov (%rax),%rcx
    mov 8(%rax),%rdx
    xor %edi,%edi
    cmp %rcx,%rdx
    setb %dil
    mov $60,%eax
    syscall
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
