# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.text
.globl _start
.type _start,@function
_start:
call fsec_live
mov %eax,%edi
mov $60,%eax
syscall
.size _start,.-_start
.section .note.GNU-stack,"",@progbits
