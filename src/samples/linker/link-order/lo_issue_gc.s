# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# #4305's garbage-collection reproducer: _start calls a and b, and nothing refers to their metadata, meta_a and
# meta_b, which --gc-sections keeps with them, as GNU ld and lld do (link-foreign dropped both).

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
    call a
    call b
    xor %edi,%edi
    mov $60,%eax
    syscall
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
