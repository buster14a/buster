# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.text
.globl fsec_live
.type fsec_live,@function
fsec_live:
mov $42,%eax
ret
.size fsec_live,.-fsec_live
.section .data.excluded,"awe",@progbits
.weak fsec_weak
.type fsec_weak,@object
fsec_weak:
.quad 1
.weak fsec_hidden_weak
.hidden fsec_hidden_weak
.type fsec_hidden_weak,@object
fsec_hidden_weak:
.quad 2
.section .note.GNU-stack,"",@progbits
