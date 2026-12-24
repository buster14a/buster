// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs both sides of abi.c or wide_abi.c, and has the assembly that shows them what C can't. clang compiles this.

// observeMemory24, observeMemory32 and observeMemory72 are one function, and abi.c declares each with its own type. It is
// called in the place of the function in abi_target and calls that, which finds its arguments where the caller put them, since
// the caller's return address is out of the way until then. It notes the address for the result, in rdi, and the one that comes
// back in rax. The x86-64 ABI wants them to be the same for an object that is returned in memory.
void (*abi_target)(void);
void* abi_given;
void* abi_returned;
__asm__(".local abi_return_address\n"
        ".comm abi_return_address, 8, 8\n"
        ".text\n"
        ".p2align 4\n"
        ".globl observeMemory24, observeMemory32, observeMemory72\n"
        "observeMemory24:\n"
        "observeMemory32:\n"
        "observeMemory72:\n"
        "    popq abi_return_address(%rip)\n"
        "    movq %rdi, abi_given(%rip)\n"
        "    call *abi_target(%rip)\n"
        "    movq %rax, abi_returned(%rip)\n"
        "    pushq abi_return_address(%rip)\n"
        "    ret\n");

// Which of xmm0 to xmm15 have anything in bits 128 to 255 of their ymm registers. wide_abi.c alone calls this.
__asm__(".globl upper_halves\n"
        "upper_halves:\n"
        "    xorl %eax, %eax\n"
        "    .irp k,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0\n"
        "    vextractf128 $1, %ymm\\k, -24(%rsp)\n"
        "    movq -24(%rsp), %rcx\n"
        "    orq -16(%rsp), %rcx\n"
        "    negq %rcx\n"
        "    adcl %eax, %eax\n"
        "    .endr\n"
        "    ret\n");

int run_a(void);
int run_b(void);

int main(void)
{
    const int a = run_a();
    const int b = run_b();
    return a | b;
}
