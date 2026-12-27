# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.text
.globl fsec_live
.type fsec_live,@function
fsec_live:
mov $42,%eax
ret
.size fsec_live,.-fsec_live
.section .text.excluded,"e",@progbits
.globl fsec_discarded
.type fsec_discarded,@function
fsec_discarded:
call fsec_missing
ret
.size fsec_discarded,.-fsec_discarded
.section .data.excluded,"e",@progbits
.globl fsec_data
fsec_data:
.quad fsec_missing
.section .note.GNU-stack,"",@progbits
