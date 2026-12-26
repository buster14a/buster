# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

.section .text.start,"ax",@progbits
.globl _start
_start:
    lea roots(%rip), %rax
    mov $6, %edi
    call even0
    mov %eax, %ebx
    mov $5, %edi
    call even1
    lea (%rax,%rbx), %edi
    mov $60, %eax
    syscall

# Both pairs of recursive calls must fold, even across object files. The two
# different base cases keep the even and odd groups distinct.
.section .text.even0,"ax",@progbits
.globl even0
even0:
    .cfi_startproc
    test %edi, %edi
    je 1f
    dec %edi
    jmp odd0
1:  mov $19, %eax
    ret
    .cfi_endproc

.section .text.odd0,"ax",@progbits
.globl odd0
odd0:
    .cfi_startproc
    test %edi, %edi
    je 1f
    dec %edi
    jmp even0
1:  mov $23, %eax
    ret
    .cfi_endproc

# A difference at the far end of an otherwise identical cycle must propagate
# back through two rounds. value0 and value1 are writable and never fold.
.macro near index
.section .text.head\index,"ax",@progbits
.globl head\index
head\index:
    jmp middle\index
.section .text.middle\index,"ax",@progbits
.globl middle\index
middle\index:
    nop
    jmp tail\index
.section .text.tail\index,"ax",@progbits
.globl tail\index
tail\index:
    lea head\index(%rip), %rax
    mov value\index(%rip), %eax
    ret
.section .data.value\index,"aw",@progbits
.globl value\index
value\index:
    .long 1

.section .text.self\index,"ax",@progbits
.globl self\index
self\index:
    call self\index
    ret
.section .text.addend\index,"ax",@progbits
.globl addend\index
addend\index:
    lea value0+\index(%rip), %rax
    ret
.section .rodata.literal\index,"a",@progbits
.globl literal\index
literal\index:
    .long 123
.section .rodata.observed\index,"a",@progbits
.globl observed\index
observed\index:
    .long 456
.addrsig_sym observed\index
.section registry\index,"ax",@progbits
.globl record\index
record\index:
    nop
    ret
.endm
.addrsig
near 0
near 1

# Matching text with different personalities must stay separate.
.macro handler index
.section .text.handler\index,"ax",@progbits
.globl handler\index
handler\index:
    .cfi_startproc
    .cfi_personality 0x1b, personality\index
    xor %eax, %eax
    ret
    .cfi_endproc
.section .text.personality\index,"ax",@progbits
.globl personality\index
personality\index:
    mov $\index, %eax
    ret
.endm
handler 0
handler 1

.section .data.roots,"aw",@progbits
roots:
    .quad head0, head1, self0, self1, addend0, addend1
    .quad literal0, literal1, observed0, observed1
    .quad handler0, handler1, record0, record1

.section .text.unused,"ax",@progbits
.globl unused
unused:
    call unused
    ret
.section .note.GNU-stack,"",@progbits

# A reference to the removed body gets a tombstone even though its symbol
# is still defined at the address of the winner.
.section .debug_info,"",@progbits
    .quad even0, even1
