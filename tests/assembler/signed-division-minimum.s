# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# GNU as supplies these frozen results. Clang 23.1.4 faults on the signed-minimum / -1 case.
.data
signed_division_minimum:
.quad 0x8000000000000000 / -1, 0x8000000000000000
.quad 0x8000000000000000 % -1, 0
.quad 0x8000000000000000 / 0xffffffffffffffff, 0x8000000000000000
.quad 0x8000000000000000 % 0xffffffffffffffff, 0
.quad (-9223372036854775807 - 1) / -1, 0x8000000000000000
.quad (-9223372036854775807 - 1) % -1, 0
.quad (0x8000000000000000 / -1) / 2, 0xc000000000000000
.quad (0x8000000000000000 / 0xffffffffffffffff) % 3, 0xfffffffffffffffe
