# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Each expression is followed by its frozen 64-bit result. Clang 23.1.4 and GNU as agree on every row.
.data
signed_division:
.quad 0xffffffffffffffff / 2, 0
.quad 0xffffffffffffffff % 2, 0xffffffffffffffff
.quad 0x8000000000000000 / 2, 0xc000000000000000
.quad 0x8000000000000000 % 3, 0xfffffffffffffffe
.quad -1 / 2, 0
.quad -1 % 2, 0xffffffffffffffff
.quad 7 / 0xfffffffffffffffe, 0xfffffffffffffffd
.quad 7 % 0xfffffffffffffffe, 1
.quad 0xffffffffffffffff / 0xfffffffffffffffe, 0
.quad 0xffffffffffffffff % 0xfffffffffffffffe, 0xffffffffffffffff
.quad 0x8000000000000000 / 0x8000000000000000, 1
.quad 0x8000000000000000 % 0x8000000000000000, 0
.quad 9223372036854775808 / 2, 0xc000000000000000
.quad 18446744073709551615 % 3, 0xffffffffffffffff
.quad (9223372036854775807 + 1) / 2, 0xc000000000000000
.quad (-9223372036854775807 - 1) % 3, 0xfffffffffffffffe
.quad (0x7fffffffffffffff * 2) / 3, 0
.quad (0x7fffffffffffffff * 2) % 3, 0xfffffffffffffffe
.quad 9 / (0xfffffffffffffffe / 2), 0xfffffffffffffff7
.quad 9 % (0xfffffffffffffffe / 2), 0
.quad 7 / 3, 2
.quad 7 % 3, 1
.quad -7 / -2, 3
.quad -7 % -2, 0xffffffffffffffff
