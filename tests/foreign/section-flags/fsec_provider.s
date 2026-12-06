# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.text
.globl fsec_live
.type fsec_live,@function
fsec_live:
.cfi_startproc
mov $42,%eax
ret
.cfi_endproc
.size fsec_live,.-fsec_live
.section .text.excluded,"axe",@progbits
.globl fsec_discarded
.type fsec_discarded,@function
fsec_discarded:
.cfi_startproc
call fsec_missing
ret
.cfi_endproc
.size fsec_discarded,.-fsec_discarded
.section .data.excluded,"awe",@progbits
.globl fsec_data
fsec_data:
.quad fsec_missing
.globl _end
_end:
.quad 0
.globl __start_fsec_visible
__start_fsec_visible:
.quad 0
.section fsec_visible,"a",@progbits
.quad 1
.section fsec_hidden,"ae",@progbits
.quad 2
.data
.weak __start_fsec_hidden
.quad __start_fsec_hidden
.section .note.GNU-stack,"",@progbits
