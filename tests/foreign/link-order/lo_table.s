# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# SHF_LINK_ORDER tables (#4305). Three functions whose alignments make link-foreign's text order (lo_b, lo_c, lo_a:
# the largest alignment first) differ from their input order, which GNU ld and lld keep. Each has an entry in lo_meta,
# a table that __start_lo_meta and __stop_lo_meta bound, in input order; lo_a and lo_c have one in lo_free too, which
# nothing bounds. lo_b is hidden: a shared library exports lo_a, lo_c and lo_check alone, so that section GC may drop
# lo_b and its entry. The sections are writable, so that a PIE or a shared library relocates the entries.

.section .text.lo_a,"ax",@progbits
.p2align 0
.globl lo_a
.type lo_a,@function
lo_a:
    ret
.size lo_a,.-lo_a
.section lo_meta,"awo",@progbits,.text.lo_a
.p2align 3
.quad lo_a
.section lo_free,"awo",@progbits,.text.lo_a
.p2align 3
.Llo_free_a:
.quad lo_a

.section .text.lo_b,"ax",@progbits
.p2align 6
.globl lo_b
.hidden lo_b
.type lo_b,@function
lo_b:
    ret
.size lo_b,.-lo_b
.section lo_meta,"awo",@progbits,.text.lo_b,unique,1
.p2align 3
.quad lo_b

.section .text.lo_c,"ax",@progbits
.p2align 5
.globl lo_c
.type lo_c,@function
lo_c:
    ret
.size lo_c,.-lo_c
.section lo_meta,"awo",@progbits,.text.lo_c,unique,2
.p2align 3
.quad lo_c
.section lo_free,"awo",@progbits,.text.lo_c,unique,3
.p2align 3
.Llo_free_c:
.quad lo_c

# lo_check: lo_meta's entry count, plus 100 if its entries aren't in their functions' address order, plus 50 if
# lo_free's two entries aren't.
.section .text.lo_check,"ax",@progbits
.globl lo_check
.type lo_check,@function
lo_check:
    lea __start_lo_meta(%rip),%rsi
    lea __stop_lo_meta(%rip),%rdx
    mov %rdx,%rax
    sub %rsi,%rax
    shr $3,%eax
    xor %r8d,%r8d
1:
    lea 8(%rsi),%rcx
    cmp %rdx,%rcx
    jae 2f
    mov (%rsi),%rcx
    mov $100,%r9d
    cmp 8(%rsi),%rcx
    cmovae %r9d,%r8d
    add $8,%rsi
    jmp 1b
2:
    add %r8d,%eax
    lea .Llo_free_a(%rip),%rcx
    lea .Llo_free_c(%rip),%rdx
    cmp %rdx,%rcx
    setb %cl
    mov .Llo_free_a(%rip),%rdx
    cmp .Llo_free_c(%rip),%rdx
    setb %dl
    lea 50(%rax),%r9d
    cmp %cl,%dl
    cmovne %r9d,%eax
    ret
.size lo_check,.-lo_check
.section .note.GNU-stack,"",@progbits
