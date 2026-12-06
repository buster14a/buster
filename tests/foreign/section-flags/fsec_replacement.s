# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.text
.globl fsec_discarded
.type fsec_discarded,@function
fsec_discarded:
mov $42,%eax
ret
.size fsec_discarded,.-fsec_discarded
.section .note.GNU-stack,"",@progbits
