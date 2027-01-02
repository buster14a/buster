// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs both sides of abi.c or wide_abi.c, and has the assembly that shows them what C can't. clang compiles this.
// Without -DWIDE_PROBE (as wf_opt_abi uses with abi.c, or ordinary wide_abi.c builds with only -DWIDE), this file contains
// only the base ABI harness (observeMemory*, upper_halves, run_a, run_b) with zero probe globals, code or assembly.
// With -DWIDE_PROBE, it also provides `--probe ...` to observe and verify exact SysV x86-64 passing and return locations
// for wide vectors and aggregates (#7194) without relying on mixed-compiler runs or crashes.

// observeMemory24, observeMemory32, observeMemory72 and the nested-union aliases are one function, and abi.c declares each with
// its own type. It is called in the place of the function in abi_target and calls that, which finds its arguments where the caller
// put them, since the caller's return address is out of the way until then. It notes the address for the result, in rdi, and the
// one that comes back in rax. The x86-64 ABI wants them to be the same for an object that is returned in memory.
void (*abi_target)(void);
void* abi_given;
void* abi_returned;
__asm__(".local abi_return_address\n"
        ".comm abi_return_address, 8, 8\n"
        ".text\n"
        ".p2align 4\n"
        ".globl observeMemory24, observeMemory32, observeMemory72\n"
        ".globl observeNestedX87Mem, observeNestedX87Deep, observeNestedX87Dag\n"
        "observeMemory24:\n"
        "observeMemory32:\n"
        "observeMemory72:\n"
        "observeNestedX87Mem:\n"
        "observeNestedX87Deep:\n"
        "observeNestedX87Dag:\n"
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

#ifdef WIDE_PROBE
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
// SysV x86-64 ABI location probes (#7194)
// ---------------------------------------------------------------------------
// Within each probe phase, the patterns active simultaneously occupy disjoint non-zero byte bands, and every 64-byte payload
// pattern has 64 distinct byte positions so partial-lane copies, swapped halves and cleared registers never falsely match:
//   pat_poison : 0x01..0x3E (62-byte non-zero cycle repeating at indices 62..63; disjoint from 0x00 and 0x40..0xFF)
//   pat_reg    : 0x40..0x7F (argument / caller-ret register pattern; 64 distinct bytes)
//   pat_mem    : 0x80..0xBF (argument / caller-ret memory pattern; 64 distinct bytes)
//   pat_split  : 0xC0..0xFF (v3 64-byte split ymm0+ymm1 pattern; 64 distinct bytes)
//   pat_ret    : 0x40..0x7F (callee-ret payload; reuses 0x40..0x7F in its separate phase with a distinct permutation)
//   pat_sent   : 0x80..0xBF (callee-ret hidden-buffer prefill; reuses 0x80..0xBF in its separate phase vs zeroed regs)
//   pat_snap8  : 0x40..0xFF (8x64-byte patterns for snapshot-all-8 controls; each register has 64 distinct bytes and
//                            every pair of registers differs at all 64 positions)
enum
{
    WF_PROBE_LOC_INVALID = 0,
    WF_PROBE_LOC_REGISTER = 1,
    WF_PROBE_LOC_MEMORY = 2,
    WF_PROBE_LOC_SPLIT_REGS = 3,
};

_Alignas(64) unsigned char wf_probe_pat_reg[64];
_Alignas(64) unsigned char wf_probe_pat_reg32_pad64[64];
_Alignas(64) unsigned char wf_probe_pat_mem[64];
_Alignas(64) unsigned char wf_probe_pat_split[64];
_Alignas(64) unsigned char wf_probe_pat_poison[64];
_Alignas(64) unsigned char wf_probe_pat_ret[64];
_Alignas(64) unsigned char wf_probe_pat_sent[64];
_Alignas(64) unsigned char wf_probe_pat_snap8[8][64];

_Alignas(64) unsigned char wf_probe_snap_regs[8][64];
_Alignas(64) unsigned char wf_probe_snap_stack[144];
uint64_t wf_probe_snap_gprs[6];
uint64_t wf_probe_snap_caller_rsp;
uint64_t wf_probe_snap_ret_rax;
uint64_t wf_probe_snap_before;
uint64_t wf_probe_snap_after;
uint32_t wf_probe_want_size;
uint32_t wf_probe_is_v4;
uint32_t wf_probe_al_bound;
uint32_t wf_probe_snap_stack_len;
uint32_t wf_probe_snap_called;

void* wf_probe_ret_scratch;
int wf_probe_ret_saw_hidden;
int wf_probe_ret_ptr_aligned;
uint32_t wf_probe_ret_called;
int wf_probe_callee_saved_ok;

static char wf_probe_detail[256];

int wf_probe_classify_arg(const void* bytes, unsigned long size)
{
    int loc = WF_PROBE_LOC_INVALID;
    wf_probe_detail[0] = '\0';
    if (size == 32ul || size == 64ul)
    {
        if (memcmp(bytes, wf_probe_pat_mem, size) == 0)
        {
            loc = WF_PROBE_LOC_MEMORY;
        }
        else if ((size == 32ul || wf_probe_is_v4 != 0u) && memcmp(bytes, wf_probe_pat_reg, size) == 0)
        {
            loc = WF_PROBE_LOC_REGISTER;
        }
        else if (size == 64ul && wf_probe_is_v4 == 0u && memcmp(bytes, wf_probe_pat_split, 64ul) == 0)
        {
            loc = WF_PROBE_LOC_SPLIT_REGS;
        }
        else if (memcmp(bytes, wf_probe_pat_reg, 16ul) == 0)
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "partial 16-byte register match only");
        }
        else if (size == 64ul && memcmp(bytes, wf_probe_pat_reg, 32ul) == 0)
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "partial 32-byte register match only");
        }
        else if (memcmp(bytes, wf_probe_pat_mem, 16ul) == 0)
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "partial 16-byte memory match only");
        }
        else
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "received bytes match neither full register nor full stack pattern");
        }
    }
    else
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "unexpected arg size %lu", size);
    }
    return loc;
}

void wf_probe_fill_ret(void* out, unsigned long size)
{
    volatile unsigned char* const dst = (volatile unsigned char*)out;
    for (unsigned long i = 0ul; i < size && i < 64ul; i += 1ul)
    {
        dst[i] = wf_probe_pat_ret[i];
    }
}

int wf_probe_classify_caller_ret(const void* bytes, unsigned long size)
{
    int loc = WF_PROBE_LOC_INVALID;
    wf_probe_detail[0] = '\0';
    if (wf_probe_ret_called != 1u)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "return stub called %u times (expected 1)", wf_probe_ret_called);
    }
    else if (wf_probe_ret_saw_hidden == 0)
    {
        if ((size == 32ul || wf_probe_is_v4 != 0u) && memcmp(bytes, wf_probe_pat_reg, size) == 0)
        {
            loc = WF_PROBE_LOC_REGISTER;
        }
        else if (size == 64ul && wf_probe_is_v4 == 0u && memcmp(bytes, wf_probe_pat_split, 64ul) == 0)
        {
            loc = WF_PROBE_LOC_SPLIT_REGS;
        }
        else if (memcmp(bytes, wf_probe_pat_reg, 16ul) == 0)
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "caller read only low 16 bytes from register return");
        }
        else
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "no hidden pointer passed, but caller bytes do not match register return");
        }
    }
    else if (wf_probe_ret_saw_hidden == 1)
    {
        if (wf_probe_ret_ptr_aligned == 0)
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "caller passed misaligned hidden return pointer");
        }
        else if (memcmp(bytes, wf_probe_pat_mem, size) == 0)
        {
            loc = WF_PROBE_LOC_MEMORY;
        }
        else
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "caller passed hidden pointer, but read bytes do not match memory return");
        }
    }
    else
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "unexpected rdi/rsi register state at caller return stub (%d)", wf_probe_ret_saw_hidden);
    }
    return loc;
}

// All v3 entry points below execute ONLY baseline x86-64 + AVX/AVX2 (ymm) instructions — never EVEX/zmm — so a CPU without
// AVX-512 runs every v3 probe cleanly. All v4 entry points use zmm registers and are only invoked when width == 64 on a
// capable host. Every trampoline preserves return address, stack alignment/bounds, and verifies callee-saved registers.
__asm__(
    ".text\n"
    ".macro wf_load_cs\n"
    "    movabsq $0x1111222233334444, %rbx\n"
    "    movabsq $0x2222333344445555, %r12\n"
    "    movabsq $0x3333444455556666, %r13\n"
    "    movabsq $0x4444555566667777, %r14\n"
    "    movabsq $0x5555666677778888, %r15\n"
    ".endm\n"
    ".macro wf_check_cs\n"
    "    xorl %edx, %edx\n"
    "    movabsq $0x1111222233334444, %rcx\n"
    "    xorq %rbx, %rcx\n"
    "    orq %rcx, %rdx\n"
    "    movabsq $0x2222333344445555, %rcx\n"
    "    xorq %r12, %rcx\n"
    "    orq %rcx, %rdx\n"
    "    movabsq $0x3333444455556666, %rcx\n"
    "    xorq %r13, %rcx\n"
    "    orq %rcx, %rdx\n"
    "    movabsq $0x4444555566667777, %rcx\n"
    "    xorq %r14, %rcx\n"
    "    orq %rcx, %rdx\n"
    "    movabsq $0x5555666677778888, %rcx\n"
    "    xorq %r15, %rcx\n"
    "    orq %rcx, %rdx\n"
    "    sete %cl\n"
    "    movzbl %cl, %ecx\n"
    "    movl %ecx, wf_probe_callee_saved_ok(%rip)\n"
    ".endm\n"
    ".macro wf_scrub_stack_256\n"
    "    subq $256, %rsp\n"
    "    movabsq $0x5555555555555555, %r9\n"
    "    xorl %r10d, %r10d\n"
    "91:\n"
    "    movq %r9, (%rsp,%r10,8)\n"
    "    addq $1, %r10\n"
    "    cmpq $32, %r10\n"
    "    jb 91b\n"
    "    addq $256, %rsp\n"
    ".endm\n"
    ".macro wf_poison_ymms\n"
    "    leaq wf_probe_pat_poison(%rip), %r10\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vmovdqu (%r10), %ymm\\k\n"
    "    .endr\n"
    ".endm\n"
    ".macro wf_poison_zmms\n"
    "    leaq wf_probe_pat_poison(%rip), %r10\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vmovdqu64 (%r10), %zmm\\k\n"
    "    .endr\n"
    ".endm\n"

    // 1. Callee-argument trampolines (v3 and v4):
    //    int wf_probe_call_callee_arg_v3(void* fn)
    //    int wf_probe_call_callee_arg_v4(void* fn)
    ".p2align 4\n"
    ".globl wf_probe_call_callee_arg_v3\n"
    "wf_probe_call_callee_arg_v3:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    movq %rdi, %r11\n"
    "    andq $-64, %rsp\n"
    "    subq $128, %rsp\n"
    "    leaq wf_probe_pat_mem(%rip), %rcx\n"
    "    .irp off,0,8,16,24,32,40,48,56\n"
    "    movq \\off(%rcx), %rdx\n"
    "    movq %rdx, \\off(%rsp)\n"
    "    .endr\n"
    "    leaq wf_probe_pat_poison(%rip), %rcx\n"
    "    .irp off,0,8,16,24,32,40,48,56\n"
    "    movq \\off(%rcx), %rdx\n"
    "    movq %rdx, (64+\\off)(%rsp)\n"
    "    .endr\n"
    "    wf_poison_ymms\n"
    "    cmpl $64, wf_probe_want_size(%rip)\n"
    "    je 1f\n"
    "    vmovdqu wf_probe_pat_reg(%rip), %ymm0\n"
    "    jmp 2f\n"
    "1:\n"
    "    vmovdqu wf_probe_pat_split(%rip), %ymm0\n"
    "    vmovdqu wf_probe_pat_split+32(%rip), %ymm1\n"
    "2:\n"
    "    movl wf_probe_al_bound(%rip), %eax\n"
    "    xorl %edi, %edi\n"
    "    xorl %esi, %esi\n"
    "    xorl %edx, %edx\n"
    "    xorl %ecx, %ecx\n"
    "    xorl %r8d, %r8d\n"
    "    xorl %r9d, %r9d\n"
    "    wf_load_cs\n"
    "    call *%r11\n"
    "    movl %eax, %r10d\n"
    "    vzeroupper\n"
    "    wf_check_cs\n"
    "    cmpl $1, wf_probe_callee_saved_ok(%rip)\n"
    "    je 3f\n"
    "    xorl %r10d, %r10d\n"
    "3:\n"
    "    movl %r10d, %eax\n"
    "    leaq -40(%rbp), %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_call_callee_arg_v4\n"
    "wf_probe_call_callee_arg_v4:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    movq %rdi, %r11\n"
    "    andq $-64, %rsp\n"
    "    subq $128, %rsp\n"
    "    leaq wf_probe_pat_mem(%rip), %rcx\n"
    "    .irp off,0,8,16,24,32,40,48,56\n"
    "    movq \\off(%rcx), %rdx\n"
    "    movq %rdx, \\off(%rsp)\n"
    "    .endr\n"
    "    leaq wf_probe_pat_poison(%rip), %rcx\n"
    "    .irp off,0,8,16,24,32,40,48,56\n"
    "    movq \\off(%rcx), %rdx\n"
    "    movq %rdx, (64+\\off)(%rsp)\n"
    "    .endr\n"
    "    wf_poison_zmms\n"
    "    cmpl $64, wf_probe_want_size(%rip)\n"
    "    je 1f\n"
    "    vmovdqu64 wf_probe_pat_reg32_pad64(%rip), %zmm0\n"
    "    jmp 2f\n"
    "1:\n"
    "    vmovdqu64 wf_probe_pat_reg(%rip), %zmm0\n"
    "2:\n"
    "    movl wf_probe_al_bound(%rip), %eax\n"
    "    xorl %edi, %edi\n"
    "    xorl %esi, %esi\n"
    "    xorl %edx, %edx\n"
    "    xorl %ecx, %ecx\n"
    "    xorl %r8d, %r8d\n"
    "    xorl %r9d, %r9d\n"
    "    wf_load_cs\n"
    "    call *%r11\n"
    "    movl %eax, %r10d\n"
    "    vzeroupper\n"
    "    wf_check_cs\n"
    "    cmpl $1, wf_probe_callee_saved_ok(%rip)\n"
    "    je 3f\n"
    "    xorl %r10d, %r10d\n"
    "3:\n"
    "    movl %r10d, %eax\n"
    "    leaq -40(%rbp), %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"

    // 2. Caller-argument invokers (scrub stack + poison vector regs + verify callee-saved regs):
    //    void wf_probe_invoke_caller_arg_v3(void* fn, void* stub, const void* p, uint64_t before, uint64_t after)
    //    void wf_probe_invoke_caller_arg_v4(void* fn, void* stub, const void* p, uint64_t before, uint64_t after)
    ".p2align 4\n"
    ".globl wf_probe_invoke_caller_arg_v3\n"
    "wf_probe_invoke_caller_arg_v3:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    subq $8, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    movq %rdx, %rsi\n"
    "    movq %rcx, %rdx\n"
    "    movq %r8, %rcx\n"
    "    wf_scrub_stack_256\n"
    "    wf_poison_ymms\n"
    "    wf_load_cs\n"
    "    call *%r11\n"
    "    vzeroupper\n"
    "    wf_check_cs\n"
    "    leaq -40(%rbp), %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_invoke_caller_arg_v4\n"
    "wf_probe_invoke_caller_arg_v4:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    subq $8, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    movq %rdx, %rsi\n"
    "    movq %rcx, %rdx\n"
    "    movq %r8, %rcx\n"
    "    wf_scrub_stack_256\n"
    "    wf_poison_zmms\n"
    "    wf_load_cs\n"
    "    call *%r11\n"
    "    vzeroupper\n"
    "    wf_check_cs\n"
    "    leaq -40(%rbp), %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"

    // 3. Caller-argument snapshot stubs (substituted in place of the callee):
    //    Snapshots all 8 vector registers BEFORE clobbering anything, plus GPRs and bounded stack argument area.
    ".p2align 4\n"
    ".globl wf_probe_caller_arg_stub_v3\n"
    "wf_probe_caller_arg_stub_v3:\n"
    "    leaq wf_probe_snap_regs(%rip), %r10\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vmovdqu %ymm\\k, (\\k*64)(%r10)\n"
    "    .endr\n"
    "    jmp .Lwf_probe_caller_arg_common\n"

    ".p2align 4\n"
    ".globl wf_probe_caller_arg_stub_v4\n"
    "wf_probe_caller_arg_stub_v4:\n"
    "    leaq wf_probe_snap_regs(%rip), %r10\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vmovdqu64 %zmm\\k, (\\k*64)(%r10)\n"
    "    .endr\n"

    ".Lwf_probe_caller_arg_common:\n"
    "    leaq wf_probe_snap_gprs(%rip), %r10\n"
    "    movq %rdi, 0(%r10)\n"
    "    movq %rsi, 8(%r10)\n"
    "    movq %rdx, 16(%r10)\n"
    "    movq %rcx, 24(%r10)\n"
    "    movq %r8, 32(%r10)\n"
    "    movq %r9, 40(%r10)\n"
    "    leaq 8(%rsp), %r11\n"
    "    movq %r11, wf_probe_snap_caller_rsp(%rip)\n"
    "    leaq wf_probe_snap_stack(%rip), %r10\n"
    "    movq 0(%r11), %rax\n"
    "    movq %rax, 0(%r10)\n"
    "    movq 8(%r11), %rdx\n"
    "    movq %rdx, 8(%r10)\n"
    "    movl $16, wf_probe_snap_stack_len(%rip)\n"
    "    cmpq wf_probe_snap_before(%rip), %rax\n"
    "    jne .Lwf_probe_caller_arg_done\n"
    "    cmpq wf_probe_snap_after(%rip), %rdx\n"
    "    je .Lwf_probe_caller_arg_done\n"
    "    movl $9, %ecx\n"
    "    movl $72, %eax\n"
    "    cmpl $64, wf_probe_want_size(%rip)\n"
    "    jne .Lwf_probe_caller_copy_loop\n"
    "    movl $17, %ecx\n"
    "    movl $136, %eax\n"
    ".Lwf_probe_caller_copy_loop:\n"
    "    movl %eax, wf_probe_snap_stack_len(%rip)\n"
    "    xorl %edx, %edx\n"
    "1:\n"
    "    movq (%r11,%rdx,8), %rax\n"
    "    movq %rax, (%r10,%rdx,8)\n"
    "    addq $1, %rdx\n"
    "    cmpq %rcx, %rdx\n"
    "    jb 1b\n"
    ".Lwf_probe_caller_arg_done:\n"
    "    addl $1, wf_probe_snap_called(%rip)\n"
    "    vzeroupper\n"
    "    ret\n"

    // 4. Callee-result trampolines (v3 and v4):
    //    void wf_probe_call_callee_ret_v3(void* fn, void* ret_buf)
    //    void wf_probe_call_callee_ret_v4(void* fn, void* ret_buf)
    ".p2align 4\n"
    ".globl wf_probe_call_callee_ret_v3\n"
    "wf_probe_call_callee_ret_v3:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    andq $-64, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    xorl %esi, %esi\n"
    "    xorl %edx, %edx\n"
    "    xorl %ecx, %ecx\n"
    "    xorl %r8d, %r8d\n"
    "    xorl %r9d, %r9d\n"
    "    movabsq $0xDEAD0000DEAD0000, %rax\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vpxor %ymm\\k, %ymm\\k, %ymm\\k\n"
    "    .endr\n"
    "    wf_load_cs\n"
    "    call *%r11\n"
    "    movq %rax, wf_probe_snap_ret_rax(%rip)\n"
    "    leaq wf_probe_snap_regs(%rip), %r10\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vmovdqu %ymm\\k, (\\k*64)(%r10)\n"
    "    .endr\n"
    "    vzeroupper\n"
    "    wf_check_cs\n"
    "    leaq -40(%rbp), %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_call_callee_ret_v4\n"
    "wf_probe_call_callee_ret_v4:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    andq $-64, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    xorl %esi, %esi\n"
    "    xorl %edx, %edx\n"
    "    xorl %ecx, %ecx\n"
    "    xorl %r8d, %r8d\n"
    "    xorl %r9d, %r9d\n"
    "    movabsq $0xDEAD0000DEAD0000, %rax\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vpxord %zmm\\k, %zmm\\k, %zmm\\k\n"
    "    .endr\n"
    "    wf_load_cs\n"
    "    call *%r11\n"
    "    movq %rax, wf_probe_snap_ret_rax(%rip)\n"
    "    leaq wf_probe_snap_regs(%rip), %r10\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vmovdqu64 %zmm\\k, (\\k*64)(%r10)\n"
    "    .endr\n"
    "    vzeroupper\n"
    "    wf_check_cs\n"
    "    leaq -40(%rbp), %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"

    // 5. Caller-result invokers (v3 and v4):
    //    int wf_probe_invoke_caller_ret_v3(void* fn, void* stub, void* scratch)
    //    int wf_probe_invoke_caller_ret_v4(void* fn, void* stub, void* scratch)
    ".p2align 4\n"
    ".globl wf_probe_invoke_caller_ret_v3\n"
    "wf_probe_invoke_caller_ret_v3:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    subq $8, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    movq %rdx, %rsi\n"
    "    wf_scrub_stack_256\n"
    "    wf_poison_ymms\n"
    "    wf_load_cs\n"
    "    call *%r11\n"
    "    movl %eax, %r10d\n"
    "    vzeroupper\n"
    "    wf_check_cs\n"
    "    cmpl $1, wf_probe_callee_saved_ok(%rip)\n"
    "    je 1f\n"
    "    xorl %r10d, %r10d\n"
    "1:\n"
    "    movl %r10d, %eax\n"
    "    leaq -40(%rbp), %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_invoke_caller_ret_v4\n"
    "wf_probe_invoke_caller_ret_v4:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    subq $8, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    movq %rdx, %rsi\n"
    "    wf_scrub_stack_256\n"
    "    wf_poison_zmms\n"
    "    wf_load_cs\n"
    "    call *%r11\n"
    "    movl %eax, %r10d\n"
    "    vzeroupper\n"
    "    wf_check_cs\n"
    "    cmpl $1, wf_probe_callee_saved_ok(%rip)\n"
    "    je 1f\n"
    "    xorl %r10d, %r10d\n"
    "1:\n"
    "    movl %r10d, %eax\n"
    "    leaq -40(%rbp), %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %rbp\n"
    "    ret\n"

    // 6. Caller-result stubs (substituted for the returning callee `T stub(void* safe_scratch)`):
    //    Safely distinguishes register-return callers (rdi == scratch) from memory-return callers (rdi == hidden_ptr, rsi == scratch),
    //    populates pat_mem behind rdi (with rax = rdi) AND pat_reg/pat_split in vector registers. Never writes through a
    //    misaligned hidden return pointer.
    ".p2align 4\n"
    ".globl wf_probe_caller_ret_stub_v3\n"
    "wf_probe_caller_ret_stub_v3:\n"
    "    xorl %r8d, %r8d\n"
    "    jmp .Lwf_probe_caller_ret_common\n"

    ".p2align 4\n"
    ".globl wf_probe_caller_ret_stub_v4\n"
    "wf_probe_caller_ret_stub_v4:\n"
    "    movl $1, %r8d\n"

    ".Lwf_probe_caller_ret_common:\n"
    "    movq wf_probe_ret_scratch(%rip), %r9\n"
    "    cmpq %r9, %rdi\n"
    "    jne 1f\n"
    "    movl $0, wf_probe_ret_saw_hidden(%rip)\n"
    "    movl $1, wf_probe_ret_ptr_aligned(%rip)\n"
    "    jmp 2f\n"
    "1:\n"
    "    cmpq %r9, %rsi\n"
    "    jne 5f\n"
    "    testq %rdi, %rdi\n"
    "    je 5f\n"
    "    movl $1, wf_probe_ret_saw_hidden(%rip)\n"
    "    testq $15, %rdi\n"
    "    jne 7f\n"
    "    movl $1, wf_probe_ret_ptr_aligned(%rip)\n"
    "2:\n"
    "    leaq wf_probe_pat_mem(%rip), %rcx\n"
    "    .irp off,0,8,16,24\n"
    "    movq \\off(%rcx), %rdx\n"
    "    movq %rdx, \\off(%rdi)\n"
    "    .endr\n"
    "    cmpl $64, wf_probe_want_size(%rip)\n"
    "    jne 3f\n"
    "    .irp off,32,40,48,56\n"
    "    movq \\off(%rcx), %rdx\n"
    "    movq %rdx, \\off(%rdi)\n"
    "    .endr\n"
    "3:\n"
    "    movq %rdi, %rax\n"
    "    testl %r8d, %r8d\n"
    "    jne 4f\n"
    "    wf_poison_ymms\n"
    "    cmpl $64, wf_probe_want_size(%rip)\n"
    "    je 31f\n"
    "    vmovdqu wf_probe_pat_reg(%rip), %ymm0\n"
    "    jmp 6f\n"
    "31:\n"
    "    vmovdqu wf_probe_pat_split(%rip), %ymm0\n"
    "    vmovdqu wf_probe_pat_split+32(%rip), %ymm1\n"
    "    jmp 6f\n"
    "4:\n"
    "    wf_poison_zmms\n"
    "    cmpl $64, wf_probe_want_size(%rip)\n"
    "    je 41f\n"
    "    vmovdqu64 wf_probe_pat_reg32_pad64(%rip), %zmm0\n"
    "    jmp 6f\n"
    "41:\n"
    "    vmovdqu64 wf_probe_pat_reg(%rip), %zmm0\n"
    "    jmp 6f\n"
    "5:\n"
    "    movl $-2, wf_probe_ret_saw_hidden(%rip)\n"
    "    xorl %eax, %eax\n"
    "    jmp 6f\n"
    "7:\n"
    "    movl $0, wf_probe_ret_ptr_aligned(%rip)\n"
    "    movq %rdi, %rax\n"
    "6:\n"
    "    addl $1, wf_probe_ret_called(%rip)\n"
    "    ret\n"

    // 7. Independent known assembly control stubs (positive register, positive memory with scratch copies,
    //    positive v3 split-register, 8-register snapshot controls for v3/v4, and negative malformed/partial controls).
    // --- Callee-arg controls ---
    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_arg_reg32\n"
    "wf_probe_ctrl_callee_arg_reg32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $32, %rsp\n"
    "    vmovdqu %ymm0, (%rsp)\n"
    "    movq %rsp, %rdi\n"
    "    movl $32, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_arg\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_arg_reg64\n"
    "wf_probe_ctrl_callee_arg_reg64:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $64, %rsp\n"
    "    vmovdqu64 %zmm0, (%rsp)\n"
    "    movq %rsp, %rdi\n"
    "    movl $64, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_arg\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_arg_mem32\n"
    "wf_probe_ctrl_callee_arg_mem32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    leaq 16(%rbp), %rdi\n"
    "    movl $32, %esi\n"
    "    call wf_probe_classify_arg\n"
    "    popq %rbp\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_arg_mem64\n"
    "wf_probe_ctrl_callee_arg_mem64:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    leaq 16(%rbp), %rdi\n"
    "    movl $64, %esi\n"
    "    call wf_probe_classify_arg\n"
    "    popq %rbp\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_arg_partial32\n"
    "wf_probe_ctrl_callee_arg_partial32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $32, %rsp\n"
    "    vmovdqu %xmm0, (%rsp)\n"
    "    movq $0, 16(%rsp)\n"
    "    movq $0, 24(%rsp)\n"
    "    movq %rsp, %rdi\n"
    "    movl $32, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_arg\n"
    "    leave\n"
    "    ret\n"

    // --- Caller-arg controls: (stub, p, before, after) ---
    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_arg_reg32\n"
    "wf_probe_ctrl_caller_arg_reg32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $16, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rdx, 0(%rsp)\n"
    "    movq %rcx, 8(%rsp)\n"
    "    vmovdqu (%rsi), %ymm0\n"
    "    movl $0x101, %edi\n"
    "    movl $0x202, %esi\n"
    "    movl $0x303, %edx\n"
    "    movl $0x404, %ecx\n"
    "    movl $0x505, %r8d\n"
    "    movl $0x606, %r9d\n"
    "    call *%r11\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_arg_reg64\n"
    "wf_probe_ctrl_caller_arg_reg64:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $16, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rdx, 0(%rsp)\n"
    "    movq %rcx, 8(%rsp)\n"
    "    vmovdqu64 (%rsi), %zmm0\n"
    "    movl $0x101, %edi\n"
    "    movl $0x202, %esi\n"
    "    movl $0x303, %edx\n"
    "    movl $0x404, %ecx\n"
    "    movl $0x505, %r8d\n"
    "    movl $0x606, %r9d\n"
    "    call *%r11\n"
    "    leave\n"
    "    ret\n"

    // Deliberately leaves a scratch copy in ymm0 while passing on the stack (like gcc does for WithInts).
    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_arg_mem32\n"
    "wf_probe_ctrl_caller_arg_mem32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    andq $-32, %rsp\n"
    "    subq $96, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rdx, 0(%rsp)\n"
    "    vmovdqu (%rsi), %ymm0\n"
    "    vmovdqu %ymm0, 32(%rsp)\n"
    "    movq %rcx, 64(%rsp)\n"
    "    movl $0x101, %edi\n"
    "    movl $0x202, %esi\n"
    "    movl $0x303, %edx\n"
    "    movl $0x404, %ecx\n"
    "    movl $0x505, %r8d\n"
    "    movl $0x606, %r9d\n"
    "    call *%r11\n"
    "    leave\n"
    "    ret\n"

    // Deliberately leaves scratch copies in ymm0/ymm1 while passing 64 bytes on the stack (zero AVX-512 instructions).
    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_arg_mem64\n"
    "wf_probe_ctrl_caller_arg_mem64:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    andq $-64, %rsp\n"
    "    subq $192, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rdx, 0(%rsp)\n"
    "    vmovdqu (%rsi), %ymm0\n"
    "    vmovdqu %ymm0, 64(%rsp)\n"
    "    vmovdqu 32(%rsi), %ymm1\n"
    "    vmovdqu %ymm1, 96(%rsp)\n"
    "    movq %rcx, 128(%rsp)\n"
    "    movl $0x101, %edi\n"
    "    movl $0x202, %esi\n"
    "    movl $0x303, %edx\n"
    "    movl $0x404, %ecx\n"
    "    movl $0x505, %r8d\n"
    "    movl $0x606, %r9d\n"
    "    call *%r11\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_arg_wrongreg32\n"
    "wf_probe_ctrl_caller_arg_wrongreg32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $16, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rdx, 0(%rsp)\n"
    "    movq %rcx, 8(%rsp)\n"
    "    vmovdqu wf_probe_pat_poison(%rip), %ymm0\n"
    "    vmovdqu (%rsi), %ymm1\n"
    "    movl $0x101, %edi\n"
    "    movl $0x202, %esi\n"
    "    movl $0x303, %edx\n"
    "    movl $0x404, %ecx\n"
    "    movl $0x505, %r8d\n"
    "    movl $0x606, %r9d\n"
    "    call *%r11\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_arg_partial32\n"
    "wf_probe_ctrl_caller_arg_partial32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $16, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rdx, 0(%rsp)\n"
    "    movq %rcx, 8(%rsp)\n"
    "    vmovdqu (%rsi), %xmm0\n"
    "    movl $0x101, %edi\n"
    "    movl $0x202, %esi\n"
    "    movl $0x303, %edx\n"
    "    movl $0x404, %ecx\n"
    "    movl $0x505, %r8d\n"
    "    movl $0x606, %r9d\n"
    "    call *%r11\n"
    "    leave\n"
    "    ret\n"

    // Independent 8-register snapshot controls: explicitly load distinguishable patterns into all 8 vector registers
    // before invoking the caller-arg snapshot stub (v3 ymm0..7 and v4 zmm0..7). Checked for these controls only.
    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_arg_snap8_v3\n"
    "wf_probe_ctrl_caller_arg_snap8_v3:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $16, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rdx, 0(%rsp)\n"
    "    movq %rcx, 8(%rsp)\n"
    "    leaq wf_probe_pat_snap8(%rip), %rax\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vmovdqu (\\k*64)(%rax), %ymm\\k\n"
    "    .endr\n"
    "    movl $0x101, %edi\n"
    "    movl $0x202, %esi\n"
    "    movl $0x303, %edx\n"
    "    movl $0x404, %ecx\n"
    "    movl $0x505, %r8d\n"
    "    movl $0x606, %r9d\n"
    "    call *%r11\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_arg_snap8_v4\n"
    "wf_probe_ctrl_caller_arg_snap8_v4:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $16, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rdx, 0(%rsp)\n"
    "    movq %rcx, 8(%rsp)\n"
    "    leaq wf_probe_pat_snap8(%rip), %rax\n"
    "    .irp k,0,1,2,3,4,5,6,7\n"
    "    vmovdqu64 (\\k*64)(%rax), %zmm\\k\n"
    "    .endr\n"
    "    movl $0x101, %edi\n"
    "    movl $0x202, %esi\n"
    "    movl $0x303, %edx\n"
    "    movl $0x404, %ecx\n"
    "    movl $0x505, %r8d\n"
    "    movl $0x606, %r9d\n"
    "    call *%r11\n"
    "    leave\n"
    "    ret\n"

    // --- Callee-ret controls ---
    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_ret_reg32\n"
    "wf_probe_ctrl_callee_ret_reg32:\n"
    "    vmovdqu wf_probe_pat_ret(%rip), %ymm0\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_ret_reg64\n"
    "wf_probe_ctrl_callee_ret_reg64:\n"
    "    vmovdqu64 wf_probe_pat_ret(%rip), %zmm0\n"
    "    ret\n"

    // Deliberately leaves a scratch copy in ymm0 while returning in memory (like gcc does for WithInts).
    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_ret_mem32\n"
    "wf_probe_ctrl_callee_ret_mem32:\n"
    "    vmovdqu wf_probe_pat_ret(%rip), %ymm0\n"
    "    vmovdqu %ymm0, (%rdi)\n"
    "    movq %rdi, %rax\n"
    "    ret\n"

    // Deliberately leaves scratch copies in ymm0/ymm1 while returning 64 bytes in memory (zero AVX-512).
    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_ret_mem64\n"
    "wf_probe_ctrl_callee_ret_mem64:\n"
    "    vmovdqu wf_probe_pat_ret(%rip), %ymm0\n"
    "    vmovdqu %ymm0, (%rdi)\n"
    "    vmovdqu wf_probe_pat_ret+32(%rip), %ymm1\n"
    "    vmovdqu %ymm1, 32(%rdi)\n"
    "    movq %rdi, %rax\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_ret_split64\n"
    "wf_probe_ctrl_callee_ret_split64:\n"
    "    vmovdqu wf_probe_pat_ret(%rip), %ymm0\n"
    "    vmovdqu wf_probe_pat_ret+32(%rip), %ymm1\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_ret_badrax32\n"
    "wf_probe_ctrl_callee_ret_badrax32:\n"
    "    vmovdqu wf_probe_pat_ret(%rip), %ymm0\n"
    "    vmovdqu %ymm0, (%rdi)\n"
    "    xorl %eax, %eax\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_ret_partial32\n"
    "wf_probe_ctrl_callee_ret_partial32:\n"
    "    vmovdqu wf_probe_pat_ret(%rip), %xmm0\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_callee_ret_partial64\n"
    "wf_probe_ctrl_callee_ret_partial64:\n"
    "    vmovdqu wf_probe_pat_ret(%rip), %ymm0\n"
    "    ret\n"

    // --- Caller-ret controls: (stub, scratch) ---
    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_ret_reg32\n"
    "wf_probe_ctrl_caller_ret_reg32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $32, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    call *%r11\n"
    "    vmovdqu %ymm0, (%rsp)\n"
    "    movq %rsp, %rdi\n"
    "    movl $32, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_caller_ret\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_ret_reg64\n"
    "wf_probe_ctrl_caller_ret_reg64:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $64, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    call *%r11\n"
    "    vmovdqu64 %zmm0, (%rsp)\n"
    "    movq %rsp, %rdi\n"
    "    movl $64, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_caller_ret\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_ret_mem32\n"
    "wf_probe_ctrl_caller_ret_mem32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    andq $-32, %rsp\n"
    "    subq $32, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsp, %rdi\n"
    "    call *%r11\n"
    "    movq %rsp, %rdi\n"
    "    movl $32, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_caller_ret\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_ret_mem64\n"
    "wf_probe_ctrl_caller_ret_mem64:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    andq $-64, %rsp\n"
    "    subq $64, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsp, %rdi\n"
    "    call *%r11\n"
    "    movq %rsp, %rdi\n"
    "    movl $64, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_caller_ret\n"
    "    leave\n"
    "    ret\n"

    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_ret_split64\n"
    "wf_probe_ctrl_caller_ret_split64:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    subq $64, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %rdi\n"
    "    call *%r11\n"
    "    vmovdqu %ymm0, (%rsp)\n"
    "    vmovdqu %ymm1, 32(%rsp)\n"
    "    movq %rsp, %rdi\n"
    "    movl $64, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_caller_ret\n"
    "    leave\n"
    "    ret\n"

    // Malformed caller-ret: passes hidden pointer in rdi, then reads ymm0 instead of memory (must be classified invalid).
    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_ret_mismatch32\n"
    "wf_probe_ctrl_caller_ret_mismatch32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    andq $-32, %rsp\n"
    "    subq $32, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsp, %rdi\n"
    "    call *%r11\n"
    "    vmovdqu %ymm0, (%rsp)\n"
    "    movq %rsp, %rdi\n"
    "    movl $32, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_caller_ret\n"
    "    leave\n"
    "    ret\n"

    // Malformed caller-ret: passes misaligned hidden pointer (rsp+1) with scratch in rsi. Stub must reject without writing.
    ".p2align 4\n"
    ".globl wf_probe_ctrl_caller_ret_misaligned32\n"
    "wf_probe_ctrl_caller_ret_misaligned32:\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    andq $-32, %rsp\n"
    "    subq $64, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movabsq $0xAAAAAAAAAAAAAAAA, %rax\n"
    "    .irp off,0,8,16,24,32,40,48,56\n"
    "    movq %rax, \\off(%rsp)\n"
    "    .endr\n"
    "    leaq 1(%rsp), %rdi\n"
    "    call *%r11\n"
    "    movabsq $0xAAAAAAAAAAAAAAAA, %rcx\n"
    "    xorl %edx, %edx\n"
    "    .irp off,0,8,16,24,32,40,48,56\n"
    "    movq \\off(%rsp), %rax\n"
    "    xorq %rcx, %rax\n"
    "    orq %rax, %rdx\n"
    "    .endr\n"
    "    testq %rdx, %rdx\n"
    "    jne 1f\n"
    "    movq %rsp, %rdi\n"
    "    movl $32, %esi\n"
    "    vzeroupper\n"
    "    call wf_probe_classify_caller_ret\n"
    "    leave\n"
    "    ret\n"
    "1:\n"
    "    movl $2, %eax\n"
    "    vzeroupper\n"
    "    leave\n"
    "    ret\n"

    // Symbol address tables resolved in assembly so abi_main.c never declares conflicting C prototypes against wide_abi.c.
    ".pushsection .data.rel.ro,\"aw\",@progbits\n"
    ".p2align 3\n"
    ".globl wf_probe_syms\n"
    "wf_probe_syms:\n"
    ".macro wf_probe_row_syms T\n"
    "    .quad probe_callee_arg_\\T\\()_a, probe_callee_arg_\\T\\()_b\n"
    "    .quad probe_caller_arg_\\T\\()_a, probe_caller_arg_\\T\\()_b\n"
    "    .quad probe_callee_ret_\\T\\()_a, probe_callee_ret_\\T\\()_b\n"
    "    .quad probe_caller_ret_\\T\\()_a, probe_caller_ret_\\T\\()_b\n"
    ".endm\n"
    "    wf_probe_row_syms V32\n"
    "    wf_probe_row_syms One32\n"
    "    wf_probe_row_syms WithFloat\n"
    "    wf_probe_row_syms V64\n"
    "    wf_probe_row_syms One64\n"
    "    wf_probe_row_syms WithInts\n"
    "    wf_probe_row_syms WithNothing\n"
    "    wf_probe_row_syms NoneFirst\n"
    "    .quad probe_callee_arg_NamedVarV32_a, probe_callee_arg_NamedVarV32_b\n"
    "    .quad probe_caller_arg_NamedVarV32_a, probe_caller_arg_NamedVarV32_b\n"
    "    .quad 0, 0\n"
    "    .quad 0, 0\n"
    "    wf_probe_row_syms OverAlignedDoubleUnion\n"
    "    wf_probe_row_syms OverAlignedVec16Union\n"
    "    wf_probe_row_syms OverAlignedVec32Union64\n"
    "    wf_probe_row_syms Aligned16DoubleUnion\n"

    ".globl wf_probe_stub_addrs\n"
    "wf_probe_stub_addrs:\n"
    "    .quad wf_probe_caller_arg_stub_v3\n"
    "    .quad wf_probe_caller_arg_stub_v4\n"
    "    .quad wf_probe_caller_ret_stub_v3\n"
    "    .quad wf_probe_caller_ret_stub_v4\n"

    ".globl wf_probe_ctrl_addrs\n"
    "wf_probe_ctrl_addrs:\n"
    "    .quad wf_probe_ctrl_callee_arg_reg32\n"
    "    .quad wf_probe_ctrl_callee_arg_reg64\n"
    "    .quad wf_probe_ctrl_callee_arg_mem32\n"
    "    .quad wf_probe_ctrl_callee_arg_mem64\n"
    "    .quad wf_probe_ctrl_callee_arg_partial32\n"
    "    .quad wf_probe_ctrl_caller_arg_reg32\n"
    "    .quad wf_probe_ctrl_caller_arg_reg64\n"
    "    .quad wf_probe_ctrl_caller_arg_mem32\n"
    "    .quad wf_probe_ctrl_caller_arg_mem64\n"
    "    .quad wf_probe_ctrl_caller_arg_wrongreg32\n"
    "    .quad wf_probe_ctrl_caller_arg_partial32\n"
    "    .quad wf_probe_ctrl_caller_arg_snap8_v3\n"
    "    .quad wf_probe_ctrl_caller_arg_snap8_v4\n"
    "    .quad wf_probe_ctrl_callee_ret_reg32\n"
    "    .quad wf_probe_ctrl_callee_ret_reg64\n"
    "    .quad wf_probe_ctrl_callee_ret_mem32\n"
    "    .quad wf_probe_ctrl_callee_ret_mem64\n"
    "    .quad wf_probe_ctrl_callee_ret_split64\n"
    "    .quad wf_probe_ctrl_callee_ret_badrax32\n"
    "    .quad wf_probe_ctrl_callee_ret_partial32\n"
    "    .quad wf_probe_ctrl_callee_ret_partial64\n"
    "    .quad wf_probe_ctrl_caller_ret_reg32\n"
    "    .quad wf_probe_ctrl_caller_ret_reg64\n"
    "    .quad wf_probe_ctrl_caller_ret_mem32\n"
    "    .quad wf_probe_ctrl_caller_ret_mem64\n"
    "    .quad wf_probe_ctrl_caller_ret_split64\n"
    "    .quad wf_probe_ctrl_caller_ret_mismatch32\n"
    "    .quad wf_probe_ctrl_caller_ret_misaligned32\n"
    ".popsection\n");

static int wf_probe_patterns_ready;

static void wf_probe_init_patterns(void)
{
    if (!wf_probe_patterns_ready)
    {
        for (unsigned i = 0u; i < 64u; i += 1u)
        {
            wf_probe_pat_reg[i] = (unsigned char)(0x40u | ((i ^ 0x07u) & 0x3Fu));
            wf_probe_pat_mem[i] = (unsigned char)(0x80u | ((i ^ 0x15u) & 0x3Fu));
            wf_probe_pat_split[i] = (unsigned char)(0xC0u | ((i ^ 0x2Au) & 0x3Fu));
            wf_probe_pat_poison[i] = (unsigned char)(0x01u + ((i * 7u) % 0x3Eu));
            wf_probe_pat_ret[i] = (unsigned char)(0x40u | ((i ^ 0x33u) & 0x3Fu));
            wf_probe_pat_sent[i] = (unsigned char)(0x80u | ((i ^ 0x2Du) & 0x3Fu));
            wf_probe_pat_reg32_pad64[i] = i < 32u ? wf_probe_pat_reg[i] : wf_probe_pat_poison[i];
        }
        for (unsigned k = 0u; k < 8u; k += 1u)
        {
            for (unsigned i = 0u; i < 64u; i += 1u)
            {
                wf_probe_pat_snap8[k][i] = (unsigned char)(0x40u + ((i + k * 19u) % 192u));
            }
        }
        wf_probe_patterns_ready = 1;
    }
}

int wf_probe_call_callee_arg_v3(void* fn);
int wf_probe_call_callee_arg_v4(void* fn);
void wf_probe_invoke_caller_arg_v3(void* fn, void* stub, const void* p, uint64_t before, uint64_t after);
void wf_probe_invoke_caller_arg_v4(void* fn, void* stub, const void* p, uint64_t before, uint64_t after);
void wf_probe_call_callee_ret_v3(void* fn, void* ret_buf);
void wf_probe_call_callee_ret_v4(void* fn, void* ret_buf);
int wf_probe_invoke_caller_ret_v3(void* fn, void* stub, void* scratch);
int wf_probe_invoke_caller_ret_v4(void* fn, void* stub, void* scratch);

typedef struct WfProbeSyms WfProbeSyms;
struct WfProbeSyms
{
    void* callee_arg[2];
    void* caller_arg[2];
    void* callee_ret[2];
    void* caller_ret[2];
};

enum
{
    WF_STUB_CALLER_ARG_V3 = 0,
    WF_STUB_CALLER_ARG_V4 = 1,
    WF_STUB_CALLER_RET_V3 = 2,
    WF_STUB_CALLER_RET_V4 = 3,
};

enum
{
    WF_CTRL_CALLEE_ARG_REG32 = 0,
    WF_CTRL_CALLEE_ARG_REG64,
    WF_CTRL_CALLEE_ARG_MEM32,
    WF_CTRL_CALLEE_ARG_MEM64,
    WF_CTRL_CALLEE_ARG_PARTIAL32,
    WF_CTRL_CALLER_ARG_REG32,
    WF_CTRL_CALLER_ARG_REG64,
    WF_CTRL_CALLER_ARG_MEM32,
    WF_CTRL_CALLER_ARG_MEM64,
    WF_CTRL_CALLER_ARG_WRONGREG32,
    WF_CTRL_CALLER_ARG_PARTIAL32,
    WF_CTRL_CALLER_ARG_SNAP8_V3,
    WF_CTRL_CALLER_ARG_SNAP8_V4,
    WF_CTRL_CALLEE_RET_REG32,
    WF_CTRL_CALLEE_RET_REG64,
    WF_CTRL_CALLEE_RET_MEM32,
    WF_CTRL_CALLEE_RET_MEM64,
    WF_CTRL_CALLEE_RET_SPLIT64,
    WF_CTRL_CALLEE_RET_BADRAX32,
    WF_CTRL_CALLEE_RET_PARTIAL32,
    WF_CTRL_CALLEE_RET_PARTIAL64,
    WF_CTRL_CALLER_RET_REG32,
    WF_CTRL_CALLER_RET_REG64,
    WF_CTRL_CALLER_RET_MEM32,
    WF_CTRL_CALLER_RET_MEM64,
    WF_CTRL_CALLER_RET_SPLIT64,
    WF_CTRL_CALLER_RET_MISMATCH32,
    WF_CTRL_CALLER_RET_MISALIGNED32,
    WF_CTRL_COUNT,
};

extern const WfProbeSyms wf_probe_syms[13];
extern void* const wf_probe_stub_addrs[4];
extern void* const wf_probe_ctrl_addrs[WF_CTRL_COUNT];

typedef struct WfProbeRow WfProbeRow;
struct WfProbeRow
{
    const char* name;
    const char* label;
    uint32_t size;
    int has_ret;
    int is_variadic;
    int v3_arg;
    int v3_ret;
    int v4_arg;
    int v4_ret;
    int clang_v3_arg;
    int clang_v3_ret;
    int clang_v4_arg;
    int clang_v4_ret;
    const char* clang_arg_exc;
    const char* clang_ret_exc;
};

static const WfProbeRow wf_probe_rows[13] = {
    {
        "V32",
        "32-byte vector",
        32u,
        1,
        0,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        NULL,
        NULL,
    },
    {
        "One32",
        "struct of one 32-byte vector",
        32u,
        1,
        0,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        NULL,
        NULL,
    },
    {
        "WithFloat",
        "union of 32-byte vector and float",
        32u,
        1,
        0,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        NULL,
        NULL,
    },
    {
        "V64",
        "64-byte vector",
        64u,
        1,
        0,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_SPLIT_REGS,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        NULL,
        "clang exception: 64-byte vector returned without AVX-512 across registers",
    },
    {
        "One64",
        "struct of one 64-byte vector",
        64u,
        1,
        0,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        NULL,
        NULL,
    },
    {
        "WithInts",
        "union of 32-byte vector and int[8]",
        32u,
        1,
        0,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        "clang exception: union of vector and int[8] in register",
        "clang exception: union of vector and int[8] in register",
    },
    {
        "WithNothing",
        "struct of 32-byte vector and empty member",
        32u,
        1,
        0,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        "clang exception: struct with empty member in memory",
        "clang exception: struct with empty member in memory",
    },
    {
        "NoneFirst",
        "struct of zero-length array and 32-byte vector",
        32u,
        1,
        0,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        "clang exception: struct with zero-length array in memory",
        "clang exception: struct with zero-length array in memory",
    },
    {
        "NamedVarV32",
        "named variadic 32-byte vector",
        32u,
        0,
        1,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_INVALID,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_INVALID,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_INVALID,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_INVALID,
        "clang exception: named variadic vector in memory",
        NULL,
    },
    {
        "OverAlignedDoubleUnion",
        "union of aligned(32) double-struct[1] and 32-byte vector (#7234-#7237)",
        32,
        1,
        0,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        NULL,
        NULL,
    },
    {
        "OverAlignedVec16Union",
        "union of aligned(32) vec16-struct[1] and 32-byte vector (#7240-#7241)",
        32,
        1,
        0,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        NULL,
        NULL,
    },
    {
        "OverAlignedVec32Union64",
        "union of aligned(64) vec32-struct[1] and 64-byte vector",
        64,
        1,
        0,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        WF_PROBE_LOC_MEMORY,
        NULL,
        NULL,
    },
    {
        "Aligned16DoubleUnion",
        "union of aligned(16) double-struct[1] and 32-byte vector (control)",
        32,
        1,
        0,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        WF_PROBE_LOC_REGISTER,
        NULL,
        NULL,
    },
};

static uint64_t wf_probe_seq;

static const char* wf_probe_loc_name(int loc, uint32_t size)
{
    const char* name = "invalid";
    if (loc == WF_PROBE_LOC_REGISTER)
    {
        name = size == 64u ? "register(zmm0)" : "register(ymm0)";
    }
    else if (loc == WF_PROBE_LOC_MEMORY)
    {
        name = "memory";
    }
    else if (loc == WF_PROBE_LOC_SPLIT_REGS)
    {
        name = "split-registers(ymm0+ymm1)";
    }
    return name;
}

static int wf_probe_flip_loc(int loc)
{
    return loc == WF_PROBE_LOC_MEMORY ? WF_PROBE_LOC_REGISTER : WF_PROBE_LOC_MEMORY;
}

static int wf_probe_run_callee_arg(void* fn, uint32_t size, int is_v4, uint32_t al_bound)
{
    wf_probe_want_size = size;
    wf_probe_is_v4 = is_v4 ? 1u : 0u;
    wf_probe_al_bound = al_bound;
    wf_probe_callee_saved_ok = 0;
    wf_probe_detail[0] = '\0';
    const int loc = is_v4 ? wf_probe_call_callee_arg_v4(fn) : wf_probe_call_callee_arg_v3(fn);
    int result = loc;
    if (wf_probe_callee_saved_ok == 0)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "callee-saved register clobbered");
        result = WF_PROBE_LOC_INVALID;
    }
    return result;
}

static int wf_probe_run_caller_arg(void* fn, uint32_t size, int is_v4)
{
    int loc = WF_PROBE_LOC_INVALID;
    wf_probe_seq += 1u;
    const uint64_t before = 0x13579BDF2468ACE0ULL ^ (wf_probe_seq * 0x9E3779B97F4A7C15ULL);
    const uint64_t after = 0xFDB97531ECA86420ULL ^ (wf_probe_seq * 0xBF58476D1CE4E5B9ULL);
    wf_probe_want_size = size;
    wf_probe_is_v4 = is_v4 ? 1u : 0u;
    wf_probe_snap_before = before;
    wf_probe_snap_after = after;
    wf_probe_snap_called = 0u;
    wf_probe_snap_stack_len = 0u;
    wf_probe_callee_saved_ok = 0;
    wf_probe_detail[0] = '\0';
    memset(wf_probe_snap_regs, 0, sizeof(wf_probe_snap_regs));
    memset(wf_probe_snap_stack, 0, sizeof(wf_probe_snap_stack));
    memset(wf_probe_snap_gprs, 0, sizeof(wf_probe_snap_gprs));

    if (is_v4)
    {
        wf_probe_invoke_caller_arg_v4(fn, wf_probe_stub_addrs[WF_STUB_CALLER_ARG_V4], wf_probe_pat_reg, before, after);
    }
    else
    {
        wf_probe_invoke_caller_arg_v3(fn, wf_probe_stub_addrs[WF_STUB_CALLER_ARG_V3], wf_probe_pat_reg, before, after);
    }

    uint64_t q0 = 0u;
    uint64_t q1 = 0u;
    memcpy(&q0, wf_probe_snap_stack, sizeof(q0));
    memcpy(&q1, wf_probe_snap_stack + 8u, sizeof(q1));

    const int gprs_ok = wf_probe_snap_gprs[0] == 0x101u && wf_probe_snap_gprs[1] == 0x202u && wf_probe_snap_gprs[2] == 0x303u &&
                        wf_probe_snap_gprs[3] == 0x404u && wf_probe_snap_gprs[4] == 0x505u && wf_probe_snap_gprs[5] == 0x606u;
    if (wf_probe_callee_saved_ok == 0)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "callee-saved register clobbered");
    }
    else if (wf_probe_snap_called != 1u)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "caller stub called %u times (expected 1)", wf_probe_snap_called);
    }
    else if (!gprs_ok)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "integer argument registers g1..g6 corrupted");
    }
    else if ((wf_probe_snap_caller_rsp & 15u) != 0u)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "caller rsp %#llx not 16-byte aligned", (unsigned long long)wf_probe_snap_caller_rsp);
    }
    else if (q0 != before)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "missing before sentinel at caller_rsp+0");
    }
    else if (wf_probe_snap_stack_len == 16u && q1 == after)
    {
        // Zero stack argument bytes consumed: value must be in vector register 0 (or split ymm0+ymm1 for v3 64B).
        if ((size == 32u || is_v4) && memcmp(wf_probe_snap_regs[0], wf_probe_pat_reg, size) == 0)
        {
            loc = WF_PROBE_LOC_REGISTER;
        }
        else if (!is_v4 && size == 64u && memcmp(wf_probe_snap_regs[0], wf_probe_pat_reg, 32u) == 0 &&
                 memcmp(wf_probe_snap_regs[1], wf_probe_pat_reg + 32u, 32u) == 0)
        {
            loc = WF_PROBE_LOC_SPLIT_REGS;
        }
        else
        {
            int found_other = -1;
            for (int k = 1; k < 8 && found_other < 0; k += 1)
            {
                if ((size == 32u || is_v4) && memcmp(wf_probe_snap_regs[k], wf_probe_pat_reg, size) == 0)
                {
                    found_other = k;
                }
            }
            if (found_other >= 0)
            {
                snprintf(wf_probe_detail, sizeof(wf_probe_detail), "found full argument in %s%d instead of %s0",
                         size == 64u ? "zmm" : "ymm", found_other, size == 64u ? "zmm" : "ymm");
            }
            else if (memcmp(wf_probe_snap_regs[0], wf_probe_pat_reg, 16u) == 0)
            {
                snprintf(wf_probe_detail, sizeof(wf_probe_detail), "partial 16-byte match in xmm0 only");
            }
            else if (size == 64u && memcmp(wf_probe_snap_regs[0], wf_probe_pat_reg, 32u) == 0)
            {
                snprintf(wf_probe_detail, sizeof(wf_probe_detail), "partial 32-byte match in ymm0 only");
            }
            else
            {
                snprintf(wf_probe_detail, sizeof(wf_probe_detail), "register stack layout seen, but no full-width match in vector registers 0..7");
            }
        }
    }
    else
    {
        const uint32_t need_len = size == 64u ? 136u : 72u;
        const uint32_t arg_off = size;
        const uint32_t after_off = size * 2u;
        uint64_t got_after = 0u;
        if (wf_probe_snap_stack_len == need_len)
        {
            memcpy(&got_after, wf_probe_snap_stack + after_off, sizeof(got_after));
        }
        if (wf_probe_snap_stack_len != need_len)
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "unexpected stack snapshot length %u (expected %u)", wf_probe_snap_stack_len, need_len);
        }
        else if ((wf_probe_snap_caller_rsp % size) != 0u)
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "caller rsp %#llx not %u-byte aligned for memory argument",
                     (unsigned long long)wf_probe_snap_caller_rsp, size);
        }
        else if (got_after != after)
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "missing after sentinel at caller_rsp+%u", after_off);
        }
        else if (memcmp(wf_probe_snap_stack + arg_off, wf_probe_pat_reg, size) == 0)
        {
            loc = WF_PROBE_LOC_MEMORY;
        }
        else
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "stack argument bytes at caller_rsp+%u do not match full %u-byte payload", arg_off, size);
        }
    }
    return loc;
}

static int wf_probe_run_snap8_control(void* fn, uint32_t size, int is_v4)
{
    int loc = WF_PROBE_LOC_INVALID;
    wf_probe_seq += 1u;
    const uint64_t before = 0x13579BDF2468ACE0ULL ^ (wf_probe_seq * 0x9E3779B97F4A7C15ULL);
    const uint64_t after = 0xFDB97531ECA86420ULL ^ (wf_probe_seq * 0xBF58476D1CE4E5B9ULL);
    wf_probe_want_size = size;
    wf_probe_is_v4 = is_v4 ? 1u : 0u;
    wf_probe_snap_before = before;
    wf_probe_snap_after = after;
    wf_probe_snap_called = 0u;
    wf_probe_snap_stack_len = 0u;
    wf_probe_callee_saved_ok = 0;
    wf_probe_detail[0] = '\0';
    memset(wf_probe_snap_regs, 0, sizeof(wf_probe_snap_regs));
    memset(wf_probe_snap_stack, 0, sizeof(wf_probe_snap_stack));
    memset(wf_probe_snap_gprs, 0, sizeof(wf_probe_snap_gprs));

    if (is_v4)
    {
        wf_probe_invoke_caller_arg_v4(fn, wf_probe_stub_addrs[WF_STUB_CALLER_ARG_V4], wf_probe_pat_reg, before, after);
    }
    else
    {
        wf_probe_invoke_caller_arg_v3(fn, wf_probe_stub_addrs[WF_STUB_CALLER_ARG_V3], wf_probe_pat_reg, before, after);
    }

    uint64_t q0 = 0u;
    uint64_t q1 = 0u;
    memcpy(&q0, wf_probe_snap_stack, sizeof(q0));
    memcpy(&q1, wf_probe_snap_stack + 8u, sizeof(q1));
    const int gprs_ok = wf_probe_snap_gprs[0] == 0x101u && wf_probe_snap_gprs[1] == 0x202u && wf_probe_snap_gprs[2] == 0x303u &&
                        wf_probe_snap_gprs[3] == 0x404u && wf_probe_snap_gprs[4] == 0x505u && wf_probe_snap_gprs[5] == 0x606u;

    if (wf_probe_callee_saved_ok == 0 || wf_probe_snap_called != 1u || !gprs_ok || (wf_probe_snap_caller_rsp & 15u) != 0u ||
        wf_probe_snap_stack_len != 16u || q0 != before || q1 != after)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "snap8 control call framing check failed");
    }
    else
    {
        int all_ok = 1;
        for (unsigned k = 0u; k < 8u && all_ok; k += 1u)
        {
            for (unsigned b = 0u; b < size && all_ok; b += 1u)
            {
                if (wf_probe_snap_regs[k][b] != wf_probe_pat_snap8[k][b])
                {
                    snprintf(wf_probe_detail, sizeof(wf_probe_detail),
                             "snapshot mismatch in %s%u byte %u: got 0x%02x, expected 0x%02x",
                             is_v4 ? "zmm" : "ymm", k, b, (unsigned)wf_probe_snap_regs[k][b], (unsigned)wf_probe_pat_snap8[k][b]);
                    all_ok = 0;
                }
            }
        }
        if (all_ok)
        {
            loc = WF_PROBE_LOC_REGISTER;
        }
    }
    return loc;
}

static int wf_probe_run_callee_ret(void* fn, uint32_t size, int is_v4)
{
    _Alignas(64) unsigned char ret_buf[64];
    int loc = WF_PROBE_LOC_INVALID;
    memcpy(ret_buf, wf_probe_pat_sent, 64u);
    wf_probe_want_size = size;
    wf_probe_is_v4 = is_v4 ? 1u : 0u;
    wf_probe_snap_ret_rax = 0u;
    wf_probe_callee_saved_ok = 0;
    wf_probe_detail[0] = '\0';
    memset(wf_probe_snap_regs, 0, sizeof(wf_probe_snap_regs));

    if (is_v4)
    {
        wf_probe_call_callee_ret_v4(fn, ret_buf);
    }
    else
    {
        wf_probe_call_callee_ret_v3(fn, ret_buf);
    }

    const int buf_matches = memcmp(ret_buf, wf_probe_pat_ret, size) == 0;
    const int buf_tail_ok = size == 64u || memcmp(ret_buf + 32u, wf_probe_pat_sent + 32u, 32u) == 0;
    const int buf_untouched = memcmp(ret_buf, wf_probe_pat_sent, 64u) == 0;
    const int rax_matches = wf_probe_snap_ret_rax == (uint64_t)(uintptr_t)ret_buf;

    if (wf_probe_callee_saved_ok == 0)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "callee-saved register clobbered");
    }
    else if (buf_matches && buf_tail_ok)
    {
        if (rax_matches)
        {
            loc = WF_PROBE_LOC_MEMORY;
        }
        else
        {
            snprintf(wf_probe_detail, sizeof(wf_probe_detail), "hidden return buffer written, but rax=%#llx != ret_buf=%#llx",
                     (unsigned long long)wf_probe_snap_ret_rax, (unsigned long long)(uintptr_t)ret_buf);
        }
    }
    else if (!buf_untouched)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "hidden return buffer partially or invalidly overwritten");
    }
    else if ((size == 32u || is_v4) && memcmp(wf_probe_snap_regs[0], wf_probe_pat_ret, size) == 0)
    {
        loc = WF_PROBE_LOC_REGISTER;
    }
    else if (!is_v4 && size == 64u && memcmp(wf_probe_snap_regs[0], wf_probe_pat_ret, 32u) == 0 &&
             memcmp(wf_probe_snap_regs[1], wf_probe_pat_ret + 32u, 32u) == 0)
    {
        loc = WF_PROBE_LOC_SPLIT_REGS;
    }
    else if (memcmp(wf_probe_snap_regs[0], wf_probe_pat_ret, 16u) == 0)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "partial 16-byte match in xmm0 only");
    }
    else if (size == 64u && memcmp(wf_probe_snap_regs[0], wf_probe_pat_ret, 32u) == 0)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "partial 32-byte match in ymm0 only");
    }
    else
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "hidden buffer untouched and no full-width return value in vector registers");
    }
    return loc;
}

static int wf_probe_run_caller_ret(void* fn, uint32_t size, int is_v4)
{
    _Alignas(64) unsigned char scratch[64];
    memcpy(scratch, wf_probe_pat_sent, 64u);
    wf_probe_want_size = size;
    wf_probe_is_v4 = is_v4 ? 1u : 0u;
    wf_probe_ret_scratch = scratch;
    wf_probe_ret_saw_hidden = -1;
    wf_probe_ret_ptr_aligned = 0;
    wf_probe_ret_called = 0u;
    wf_probe_callee_saved_ok = 0;
    wf_probe_detail[0] = '\0';

    const int loc = is_v4 ? wf_probe_invoke_caller_ret_v4(fn, wf_probe_stub_addrs[WF_STUB_CALLER_RET_V4], scratch)
                          : wf_probe_invoke_caller_ret_v3(fn, wf_probe_stub_addrs[WF_STUB_CALLER_RET_V3], scratch);
    int result = loc;
    if (wf_probe_callee_saved_ok == 0)
    {
        snprintf(wf_probe_detail, sizeof(wf_probe_detail), "callee-saved register clobbered");
        result = WF_PROBE_LOC_INVALID;
    }
    return result;
}

static int wf_probe_report_one(const char* compiler, const char* config, const char* side, const char* type_name,
                               const char* label, uint32_t size, const char* dir, int expected, int observed,
                               int report_only, int flipped, const char* exc)
{
    int ok = 1;
    if (report_only)
    {
        ok = observed != WF_PROBE_LOC_INVALID;
        printf("%s compiler=\"%s\" config=\"%s\" side=%s type=%s (%s) dir=%s observed=%s\n",
               ok ? "OBS " : "FAIL", compiler, config, side, type_name, label, dir, wf_probe_loc_name(observed, size));
        if (!ok && wf_probe_detail[0] != '\0')
        {
            printf("  detail: %s\n", wf_probe_detail);
        }
    }
    else
    {
        ok = observed == expected;
        printf("%s compiler=\"%s\" config=\"%s\" side=%s type=%s (%s) dir=%s expected=%s%s observed=%s%s%s%s\n",
               ok ? "PASS" : "FAIL", compiler, config, side, type_name, label, dir, wf_probe_loc_name(expected, size),
               flipped ? "(flipped)" : "", wf_probe_loc_name(observed, size), exc != NULL ? " [" : "", exc != NULL ? exc : "",
               exc != NULL ? "]" : "");
        if (!ok && wf_probe_detail[0] != '\0')
        {
            printf("  detail: %s\n", wf_probe_detail);
        }
    }
    return ok;
}

static int wf_probe_run_controls(int is_v4, const char* config, const char* flip_ctrl)
{
    int ok = 1;
    const int flip_reg = flip_ctrl != NULL && strcmp(flip_ctrl, "reg") == 0;
    const int flip_mem = flip_ctrl != NULL && strcmp(flip_ctrl, "mem") == 0;
    const struct
    {
        const char* name;
        const char* label;
        uint32_t size;
        int kind; // 0=callee-arg, 1=caller-arg, 2=callee-ret, 3=caller-ret, 4=snap8-caller-arg
        int expected;
        int is_reg_ctrl;
        int is_mem_ctrl;
        int only_v3;
        int only_v4;
        int ctrl_id;
    } cases[] = {
        { "ctrl_reg32", "register stub 32B", 32u, 0, WF_PROBE_LOC_REGISTER, 1, 0, 0, 0, WF_CTRL_CALLEE_ARG_REG32 },
        { "ctrl_reg32", "register stub 32B", 32u, 1, WF_PROBE_LOC_REGISTER, 1, 0, 0, 0, WF_CTRL_CALLER_ARG_REG32 },
        { "ctrl_reg32", "register stub 32B", 32u, 2, WF_PROBE_LOC_REGISTER, 1, 0, 0, 0, WF_CTRL_CALLEE_RET_REG32 },
        { "ctrl_reg32", "register stub 32B", 32u, 3, WF_PROBE_LOC_REGISTER, 1, 0, 0, 0, WF_CTRL_CALLER_RET_REG32 },
        { "ctrl_reg64", "register stub 64B", 64u, 0, WF_PROBE_LOC_REGISTER, 1, 0, 0, 1, WF_CTRL_CALLEE_ARG_REG64 },
        { "ctrl_reg64", "register stub 64B", 64u, 1, WF_PROBE_LOC_REGISTER, 1, 0, 0, 1, WF_CTRL_CALLER_ARG_REG64 },
        { "ctrl_reg64", "register stub 64B", 64u, 2, WF_PROBE_LOC_REGISTER, 1, 0, 0, 1, WF_CTRL_CALLEE_RET_REG64 },
        { "ctrl_reg64", "register stub 64B", 64u, 3, WF_PROBE_LOC_REGISTER, 1, 0, 0, 1, WF_CTRL_CALLER_RET_REG64 },
        { "ctrl_mem32", "memory stub 32B (old buster-cc + scratch reg)", 32u, 0, WF_PROBE_LOC_MEMORY, 0, 1, 0, 0, WF_CTRL_CALLEE_ARG_MEM32 },
        { "ctrl_mem32", "memory stub 32B (old buster-cc + scratch reg)", 32u, 1, WF_PROBE_LOC_MEMORY, 0, 1, 0, 0, WF_CTRL_CALLER_ARG_MEM32 },
        { "ctrl_mem32", "memory stub 32B (old buster-cc + scratch reg)", 32u, 2, WF_PROBE_LOC_MEMORY, 0, 1, 0, 0, WF_CTRL_CALLEE_RET_MEM32 },
        { "ctrl_mem32", "memory stub 32B (old buster-cc + scratch reg)", 32u, 3, WF_PROBE_LOC_MEMORY, 0, 1, 0, 0, WF_CTRL_CALLER_RET_MEM32 },
        { "ctrl_mem64", "memory stub 64B (old buster-cc + scratch regs)", 64u, 0, WF_PROBE_LOC_MEMORY, 0, 1, 0, 0, WF_CTRL_CALLEE_ARG_MEM64 },
        { "ctrl_mem64", "memory stub 64B (old buster-cc + scratch regs)", 64u, 1, WF_PROBE_LOC_MEMORY, 0, 1, 0, 0, WF_CTRL_CALLER_ARG_MEM64 },
        { "ctrl_mem64", "memory stub 64B (old buster-cc + scratch regs)", 64u, 2, WF_PROBE_LOC_MEMORY, 0, 1, 0, 0, WF_CTRL_CALLEE_RET_MEM64 },
        { "ctrl_mem64", "memory stub 64B (old buster-cc + scratch regs)", 64u, 3, WF_PROBE_LOC_MEMORY, 0, 1, 0, 0, WF_CTRL_CALLER_RET_MEM64 },
        { "ctrl_split64", "v3 split-register stub 64B (ymm0+ymm1)", 64u, 2, WF_PROBE_LOC_SPLIT_REGS, 0, 0, 1, 0, WF_CTRL_CALLEE_RET_SPLIT64 },
        { "ctrl_split64", "v3 split-register stub 64B (ymm0+ymm1)", 64u, 3, WF_PROBE_LOC_SPLIT_REGS, 0, 0, 1, 0, WF_CTRL_CALLER_RET_SPLIT64 },
        { "ctrl_snap8_v3", "all-8-register snapshot stub (ymm0..7)", 32u, 4, WF_PROBE_LOC_REGISTER, 0, 0, 1, 0, WF_CTRL_CALLER_ARG_SNAP8_V3 },
        { "ctrl_snap8_v4", "all-8-register snapshot stub (zmm0..7)", 64u, 4, WF_PROBE_LOC_REGISTER, 0, 0, 0, 1, WF_CTRL_CALLER_ARG_SNAP8_V4 },
        { "ctrl_partial32", "malformed partial-16B callee-arg stub", 32u, 0, WF_PROBE_LOC_INVALID, 0, 0, 0, 0, WF_CTRL_CALLEE_ARG_PARTIAL32 },
        { "ctrl_wrongreg32", "malformed wrong-register (ymm1) caller-arg stub", 32u, 1, WF_PROBE_LOC_INVALID, 0, 0, 0, 0, WF_CTRL_CALLER_ARG_WRONGREG32 },
        { "ctrl_partial32", "malformed partial-16B caller-arg stub", 32u, 1, WF_PROBE_LOC_INVALID, 0, 0, 0, 0, WF_CTRL_CALLER_ARG_PARTIAL32 },
        { "ctrl_badrax32", "malformed memory-ret with bad rax", 32u, 2, WF_PROBE_LOC_INVALID, 0, 0, 0, 0, WF_CTRL_CALLEE_RET_BADRAX32 },
        { "ctrl_partial32", "malformed partial-16B callee-ret stub", 32u, 2, WF_PROBE_LOC_INVALID, 0, 0, 0, 0, WF_CTRL_CALLEE_RET_PARTIAL32 },
        { "ctrl_partial64", "malformed partial-32B callee-ret stub for 64B", 64u, 2, WF_PROBE_LOC_INVALID, 0, 0, 0, 1, WF_CTRL_CALLEE_RET_PARTIAL64 },
        { "ctrl_mismatch32", "malformed caller-ret reading reg after passing hidden ptr", 32u, 3, WF_PROBE_LOC_INVALID, 0, 0, 0, 0, WF_CTRL_CALLER_RET_MISMATCH32 },
        { "ctrl_misaligned32", "malformed caller-ret misaligned hidden ptr (must not write)", 32u, 3, WF_PROBE_LOC_INVALID, 0, 0, 0, 0, WF_CTRL_CALLER_RET_MISALIGNED32 },
    };
    static const char* const dir_names[5] = { "callee-arg", "caller-arg", "callee-ret", "caller-ret", "caller-arg" };
    for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        if ((cases[i].only_v4 && !is_v4) || (cases[i].only_v3 && is_v4))
        {
            continue;
        }
        void* const fn = wf_probe_ctrl_addrs[cases[i].ctrl_id];
        int observed = WF_PROBE_LOC_INVALID;
        if (cases[i].kind == 0)
        {
            observed = wf_probe_run_callee_arg(fn, cases[i].size, is_v4, 0u);
        }
        else if (cases[i].kind == 1)
        {
            observed = wf_probe_run_caller_arg(fn, cases[i].size, is_v4);
        }
        else if (cases[i].kind == 2)
        {
            observed = wf_probe_run_callee_ret(fn, cases[i].size, is_v4);
        }
        else if (cases[i].kind == 3)
        {
            observed = wf_probe_run_caller_ret(fn, cases[i].size, is_v4);
        }
        else
        {
            observed = wf_probe_run_snap8_control(fn, cases[i].size, is_v4);
        }
        const int flip = (flip_reg && cases[i].is_reg_ctrl) || (flip_mem && cases[i].is_mem_ctrl);
        const int expected = flip ? wf_probe_flip_loc(cases[i].expected) : cases[i].expected;
        const int pass = wf_probe_report_one("controls", config, "controls", cases[i].name, cases[i].label, cases[i].size,
                                             dir_names[cases[i].kind], expected, observed, 0, flip, NULL);
        ok = ok && pass;
    }
    return ok ? 0 : 1;
}

static int wf_probe_main(int argc, char** argv)
{
    const char* side = NULL;
    const char* compiler = "unknown";
    const char* config = "unknown";
    const char* mode = "psabi";
    const char* flip_row = NULL;
    const char* flip_dir = "both";
    const char* flip_ctrl = NULL;
    int flip_dir_set = 0;
    int width = 0;
    int usage_err = 0;

    for (int i = 2; i < argc && !usage_err; i += 1)
    {
        if (strcmp(argv[i], "--side") == 0 && i + 1 < argc)
        {
            side = argv[++i];
        }
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc)
        {
            i += 1;
            if (strcmp(argv[i], "32") == 0)
            {
                width = 32;
            }
            else if (strcmp(argv[i], "64") == 0)
            {
                width = 64;
            }
            else
            {
                usage_err = 1;
            }
        }
        else if (strcmp(argv[i], "--compiler") == 0 && i + 1 < argc)
        {
            compiler = argv[++i];
        }
        else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)
        {
            config = argv[++i];
        }
        else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc)
        {
            mode = argv[++i];
        }
        else if (strcmp(argv[i], "--flip-row") == 0 && i + 1 < argc)
        {
            flip_row = argv[++i];
        }
        else if (strcmp(argv[i], "--flip-dir") == 0 && i + 1 < argc)
        {
            flip_dir = argv[++i];
            flip_dir_set = 1;
        }
        else if (strcmp(argv[i], "--flip-control") == 0 && i + 1 < argc)
        {
            flip_ctrl = argv[++i];
        }
        else
        {
            usage_err = 1;
        }
    }

    const int is_controls = side != NULL && strcmp(side, "controls") == 0;
    const int side_idx = side != NULL && strcmp(side, "a") == 0 ? 0 : side != NULL && strcmp(side, "b") == 0 ? 1 : -1;
    const int is_clang = strcmp(mode, "clang") == 0;
    const int is_report = strcmp(mode, "report") == 0;
    const int mode_ok = strcmp(mode, "psabi") == 0 || is_clang || is_report;
    const int flip_arg = strcmp(flip_dir, "arg") == 0 || strcmp(flip_dir, "both") == 0;
    const int flip_ret = strcmp(flip_dir, "ret") == 0 || strcmp(flip_dir, "both") == 0;
    const int dir_ok = flip_arg || flip_ret;
    int flip_row_idx = -1;
    if (flip_row != NULL)
    {
        for (unsigned r = 0u; r < sizeof(wf_probe_rows) / sizeof(wf_probe_rows[0]); r += 1u)
        {
            if (strcmp(flip_row, wf_probe_rows[r].name) == 0)
            {
                flip_row_idx = (int)r;
            }
        }
    }
    int result = 2;

    if (usage_err || (!is_controls && side_idx < 0) || (width != 32 && width != 64) || !mode_ok || !dir_ok)
    {
        fprintf(stderr, "usage: --probe --side a|b|controls --width 32|64 --compiler NAME --config CFG --mode psabi|clang|report "
                        "[--flip-row NAME] [--flip-dir arg|ret|both] [--flip-control reg|mem]\n");
    }
    else if (is_controls && is_report)
    {
        fprintf(stderr, "FAIL: --mode report cannot be used with --side controls\n");
    }
    else if (is_report && (flip_row != NULL || flip_ctrl != NULL || flip_dir_set))
    {
        fprintf(stderr, "FAIL: flip selectors cannot be used with --mode report\n");
    }
    else if (is_controls && (flip_row != NULL || flip_dir_set))
    {
        fprintf(stderr, "FAIL: --flip-row and --flip-dir cannot be used with --side controls\n");
    }
    else if (!is_controls && flip_ctrl != NULL)
    {
        fprintf(stderr, "FAIL: --flip-control requires --side controls\n");
    }
    else if (flip_dir_set && flip_row == NULL)
    {
        fprintf(stderr, "FAIL: --flip-dir requires --flip-row\n");
    }
    else if (flip_ctrl != NULL && strcmp(flip_ctrl, "reg") != 0 && strcmp(flip_ctrl, "mem") != 0)
    {
        fprintf(stderr, "FAIL: unknown --flip-control '%s'\n", flip_ctrl);
    }
    else if (flip_row != NULL && flip_row_idx < 0)
    {
        fprintf(stderr, "FAIL: unknown --flip-row '%s'\n", flip_row);
    }
    else if (flip_row_idx >= 0 && wf_probe_rows[flip_row_idx].has_ret == 0 && (strcmp(flip_dir, "ret") == 0 || (flip_dir_set && flip_ret)))
    {
        fprintf(stderr, "FAIL: --flip-dir '%s' is impossible for row '%s' (no result)\n", flip_dir, flip_row);
    }
    else if (width == 64 && __builtin_cpu_supports("x86-64-v4") == 0)
    {
        fprintf(stderr, "FAIL: --width 64 probe requires an x86-64-v4 (AVX-512) CPU\n");
    }
    else
    {
        wf_probe_init_patterns();
        const int is_v4 = width == 64;
        if (is_controls)
        {
            result = wf_probe_run_controls(is_v4, config, flip_ctrl);
        }
        else
        {
            int ok = 1;
            for (unsigned r = 0u; r < sizeof(wf_probe_rows) / sizeof(wf_probe_rows[0]); r += 1u)
            {
                const WfProbeRow* const row = &wf_probe_rows[r];
                const WfProbeSyms* const syms = &wf_probe_syms[r];
                const int row_flipped = (int)r == flip_row_idx;
                int exp_arg = is_clang ? (is_v4 ? row->clang_v4_arg : row->clang_v3_arg) : (is_v4 ? row->v4_arg : row->v3_arg);
                int exp_ret = is_clang ? (is_v4 ? row->clang_v4_ret : row->clang_v3_ret) : (is_v4 ? row->v4_ret : row->v3_ret);
                const char* const exc_arg = is_clang && exp_arg != (is_v4 ? row->v4_arg : row->v3_arg) ? row->clang_arg_exc : NULL;
                const char* const exc_ret = is_clang && exp_ret != (is_v4 ? row->v4_ret : row->v3_ret) ? row->clang_ret_exc : NULL;
                const int do_flip_arg = row_flipped && flip_arg;
                const int do_flip_ret = row_flipped && flip_ret && row->has_ret;
                if (do_flip_arg)
                {
                    exp_arg = wf_probe_flip_loc(exp_arg);
                }
                if (do_flip_ret)
                {
                    exp_ret = wf_probe_flip_loc(exp_ret);
                }

                const int obs_callee_arg = wf_probe_run_callee_arg(syms->callee_arg[side_idx], row->size, is_v4, row->is_variadic ? 1u : 0u);
                ok = wf_probe_report_one(compiler, config, side, row->name, row->label, row->size, "callee-arg", exp_arg, obs_callee_arg,
                                         is_report, do_flip_arg, exc_arg) && ok;

                const int obs_caller_arg = wf_probe_run_caller_arg(syms->caller_arg[side_idx], row->size, is_v4);
                ok = wf_probe_report_one(compiler, config, side, row->name, row->label, row->size, "caller-arg", exp_arg, obs_caller_arg,
                                         is_report, do_flip_arg, exc_arg) && ok;

                if (row->has_ret)
                {
                    const int obs_callee_ret = wf_probe_run_callee_ret(syms->callee_ret[side_idx], row->size, is_v4);
                    ok = wf_probe_report_one(compiler, config, side, row->name, row->label, row->size, "callee-ret", exp_ret, obs_callee_ret,
                                             is_report, do_flip_ret, exc_ret) && ok;

                    const int obs_caller_ret = wf_probe_run_caller_ret(syms->caller_ret[side_idx], row->size, is_v4);
                    ok = wf_probe_report_one(compiler, config, side, row->name, row->label, row->size, "caller-ret", exp_ret, obs_caller_ret,
                                             is_report, do_flip_ret, exc_ret) && ok;
                }
            }
            result = ok ? 0 : 1;
        }
    }
    return result;
}
#endif // WIDE_PROBE

int run_a(void);
int run_b(void);

#ifdef WIDE_PROBE
int main(int argc, char** argv)
{
    int result;
    if (argc > 1 && strcmp(argv[1], "--probe") == 0)
    {
        result = wf_probe_main(argc, argv);
    }
    else
    {
        const int a = run_a();
        const int b = run_b();
        result = a | b;
    }
    return result;
}
#else
int main(void)
{
    const int a = run_a();
    const int b = run_b();
    return a | b;
}
#endif
