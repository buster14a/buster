# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.text
.globl fsec_live
.type fsec_live,@function
fsec_live:
mov $42,%eax
ret
.size fsec_live,.-fsec_live
.section fsec_meta,"ao",@progbits,.text
.quad fsec_live
.section .note.GNU-stack,"",@progbits
