# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# A COMDAT function with an SHF_LINK_ORDER entry outside its group (#4305), and the entry, which exits with
# lo_dup's entry count. lo_comdat2.s's copy loses: GNU ld discards its entry with it (lld refuses the link).

.section .text.lo_f,"axG",@progbits,lo_f,comdat
.globl lo_f
.type lo_f,@function
lo_f:
    ret
.size lo_f,.-lo_f
.section lo_dup,"awo",@progbits,.text.lo_f
.p2align 3
.quad lo_f

.section .text.lo_start,"ax",@progbits
.globl _start
.type _start,@function
_start:
    call lo_f
    lea __start_lo_dup(%rip),%rax
    lea __stop_lo_dup(%rip),%rdi
    sub %rax,%rdi
    shr $3,%edi
    mov $60,%eax
    syscall
.size _start,.-_start
.section .note.GNU-stack,"",@progbits
