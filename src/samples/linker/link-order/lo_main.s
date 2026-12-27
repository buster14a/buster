# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The entry for lo_table.s (#4305): calls lo_a and lo_c, never lo_b, and exits with lo_check's result.

.section .text.lo_start,"ax",@progbits
.globl _start
.type _start,@function
_start:
    and $-16,%rsp
    call lo_a@PLT
    call lo_c@PLT
    call lo_check@PLT
    mov %eax,%edi
    mov $60,%eax
    syscall
.size _start,.-_start
.section .note.GNU-stack,"",@progbits
