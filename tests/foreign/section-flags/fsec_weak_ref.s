# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.data
.weak fsec_weak
.quad fsec_weak
.weak fsec_hidden_weak
.quad fsec_hidden_weak
.section .note.GNU-stack,"",@progbits
