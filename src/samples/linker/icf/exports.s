# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

# None of the four addresses is significant inside this library. A consumer
# can still compare the two names that the library exports.
.addrsig
.macro constant name
.section .rodata.\name,"a",@progbits
.p2align 2
.globl \name
.type \name,@object
\name:
    .long 21
.size \name, .-\name
.endm
constant icf_public0
constant icf_public1
constant icf_hidden0
constant icf_hidden1
.hidden icf_hidden0, icf_hidden1

# Keep both hidden definitions live with --gc-sections.
.section .text.icf_sum,"ax",@progbits
.globl icf_sum
.type icf_sum,@function
icf_sum:
    mov icf_hidden0(%rip), %eax
    add icf_hidden1(%rip), %eax
    ret
.size icf_sum, .-icf_sum
.section .note.GNU-stack,"",@progbits
