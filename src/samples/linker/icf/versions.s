# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

# The library that shared.s's two imports of one name come from.
.symver first,foo@VERSION_1
.symver second,foo@@VERSION_2
.text
.globl first, second
.type first,@function
.type second,@function
first:
    mov $1, %eax
    ret
second:
    mov $2, %eax
    ret
.section .note.GNU-stack,"",@progbits
