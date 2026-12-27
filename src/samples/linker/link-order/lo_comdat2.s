# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# lo_comdat1.s's COMDAT function again, the losing copy, with its own SHF_LINK_ORDER entry outside the group (#4305).

.section .text.lo_f,"axG",@progbits,lo_f,comdat
.globl lo_f
.type lo_f,@function
lo_f:
    ret
.size lo_f,.-lo_f
.section lo_dup,"awo",@progbits,.text.lo_f
.p2align 3
.quad lo_f
.section .note.GNU-stack,"",@progbits
