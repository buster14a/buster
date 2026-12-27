# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# A section of lo_table.s's bounded table's name without SHF_LINK_ORDER (#4305), which link-foreign refuses beside
# the SHF_LINK_ORDER ones: GNU ld and lld keep it in place among them.

.section lo_meta,"aw",@progbits
.p2align 3
.quad 0
.section .note.GNU-stack,"",@progbits
