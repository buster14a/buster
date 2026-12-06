# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.text
.globl fsec_live
.type fsec_live,@function
fsec_live:
call fsec_discarded
ret
.size fsec_live,.-fsec_live
.section .text.excluded,"axe",@progbits
.globl fsec_discarded
.type fsec_discarded,@function
fsec_discarded:
mov $99,%eax
ret
.size fsec_discarded,.-fsec_discarded
.section .note.GNU-stack,"",@progbits
