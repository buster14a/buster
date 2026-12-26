# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

# Calls through two preemptible symbols differ unless bound locally.
.section .text.entry0,"ax",@progbits
.globl entry0
.type entry0,@function
entry0:
    jmp entry0
.section .text.entry1,"ax",@progbits
.globl entry1
.type entry1,@function
entry1:
    jmp entry1

# Two imports can have the same base name. Only the matching versions fold.
.symver old,foo@VERSION_1
.symver new,foo@VERSION_2
.section .text.ver0,"ax",@progbits
.globl ver0
ver0:
    jmp old
.section .text.ver1,"ax",@progbits
.globl ver1
ver1:
    jmp new
.section .text.ver2,"ax",@progbits
.globl ver2
ver2:
    jmp old

# These functions have the same bytes but different alignment requirements.
.section .text.align0,"ax",@progbits
.globl align0
align0:
    nop
    ret
.section .text.align1,"ax",@progbits
.p2align 5
.globl align1
align1:
    nop
    ret

# Without an address-significance table these stay distinct even though neither is exported.
.hidden constant0, constant1
.section .rodata.constant0,"a",@progbits
.globl constant0
constant0:
    .long 321
.section .rodata.constant1,"a",@progbits
.globl constant1
constant1:
    .long 321
.section .note.GNU-stack,"",@progbits
