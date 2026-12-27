# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# The qualification's refused input (src/buster/tools/ci/zen5-qualify.c): a call to a function nothing defines, which
# link-foreign must refuse with status 1 and the same diagnostic from the reference and the prepared compiler.
.intel_syntax noprefix
.text
.globl _start
.type _start, @function
_start:
    call qualification_missing_function
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
