# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# The qualification's refused input (tools/ci/zen5-qualify.sh): an unknown mnemonic, which `assemble` must reject
# with status 1 and the same diagnostic from the reference and the prepared compiler.
.intel_syntax noprefix
.text
    not_an_instruction rax, rbx
