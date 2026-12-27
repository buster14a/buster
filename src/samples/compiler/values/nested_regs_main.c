// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for src/samples/compiler/values/nested_regs.c (#5300):
// verifies exact value parity with clang and SysV callee-saved register canary
// preservation (rbx, r12, r13, r14, r15) across every call.

#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

extern long nr_for_inside(long n);
extern long nr_nested_warm(long n, const long* a);
extern long nr_sibling_fors_reuse(long n);
extern long nr_peak_after_pop(long a, long b);
extern long nr_no_frame(void);
extern long nr_volatile_nested_zero(void);
extern long nr_addr_taken_nested(long n);
extern long nr_nested_fors(int rows, int cols);
extern long nr_shadowing(long x, long y);
extern long nr_goto_blocks(int mode);
extern long nr_computed_goto(int sel);
extern long nr_switch_blocks(int k, long seed);
extern long nr_more_than_5_concurrent(long a, long* arr);
extern long nr_setjmp_volatile_nested(long seed);
extern long nr_pointee_nested_ptr(int* arr, int idx);
extern long nr_sub32_narrow(int x);
extern long nr_stmt_expr_and_brace(long a);
extern double nr_nested_fp(int n, double base);

__attribute__((noinline))
void nr_bump_int(int* p, int d)
{
    *p += d;
}

__attribute__((noinline))
long nr_clobber_call(long x)
{
    long v = x * 5 - 3;
    // Clobber all caller-saved regs and verify 16B stack alignment with movaps.
    volatile double pair[2] __attribute__((aligned(16))) = { (double)x, (double)(x + 1) };
    __asm__ volatile(
        "movaps %0, %%xmm0\n\t"
        "movaps %%xmm0, %0\n\t"
        : "+m"(pair)
        :
        : "xmm0", "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory");
    __asm__ volatile("" : "+b"(v) : : "r12", "r13", "r14", "r15", "memory");
    return v + (long)pair[0];
}

__attribute__((noinline))
void nr_do_longjmp(jmp_buf env, int code)
{
    longjmp(env, code);
}

__attribute__((noinline))
int nr_add_fn(int a, int b)
{
    return a + b;
}

__attribute__((noinline))
int nr_mul_fn(int a, int b)
{
    return a * b;
}

static const uint64_t nr_canaries[5] = {
    UINT64_C(0x13579bdf2468ace0),
    UINT64_C(0x2468ace013579bdf),
    UINT64_C(0x369cf0369cf0369c),
    UINT64_C(0x48c048c048c048c0),
    UINT64_C(0x5af05af05af05af0),
};

__attribute__((noinline))
static long nr_call_checked(void* fn, long a0, long a1, const char* tag)
{
    uint64_t after[5] = { 0, 0, 0, 0, 0 };
    long ret = 0;
    register long r_rdi __asm__("rdi") = a0;
    register long r_rsi __asm__("rsi") = a1;
    register const uint64_t* r_r9 __asm__("r9") = nr_canaries;
    register void* r_r10 __asm__("r10") = fn;
    register uint64_t* r_r11 __asm__("r11") = after;
    __asm__ volatile(
        "pushq %%rbx\n\t"
        "pushq %%r12\n\t"
        "pushq %%r13\n\t"
        "pushq %%r14\n\t"
        "pushq %%r15\n\t"
        "pushq %%r11\n\t"
        "movq 0(%%r9), %%rbx\n\t"
        "movq 8(%%r9), %%r12\n\t"
        "movq 16(%%r9), %%r13\n\t"
        "movq 24(%%r9), %%r14\n\t"
        "movq 32(%%r9), %%r15\n\t"
        "xorl %%eax, %%eax\n\t"
        "callq *%%r10\n\t"
        "popq %%r11\n\t"
        "movq %%rbx, 0(%%r11)\n\t"
        "movq %%r12, 8(%%r11)\n\t"
        "movq %%r13, 16(%%r11)\n\t"
        "movq %%r14, 24(%%r11)\n\t"
        "movq %%r15, 32(%%r11)\n\t"
        "popq %%r15\n\t"
        "popq %%r14\n\t"
        "popq %%r13\n\t"
        "popq %%r12\n\t"
        "popq %%rbx\n\t"
        : "=a"(ret), "+r"(r_rdi), "+r"(r_rsi), "+r"(r_r9), "+r"(r_r10), "+r"(r_r11)
        :
        : "rdx", "rcx", "r8", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "cc", "memory");
    static const char* const rnames[5] = { "rbx", "r12", "r13", "r14", "r15" };
    for (int i = 0; i < 5; i += 1)
    {
        if (after[i] != nr_canaries[i])
        {
            fprintf(stderr, "FAIL %s: %s clobbered (expected 0x%016lx, got 0x%016lx)\n",
                    tag, rnames[i], (unsigned long)nr_canaries[i], (unsigned long)after[i]);
            exit(1);
        }
    }
    return ret;
}

int main(void)
{
    long arr[6] = { 10, 25, -7, 42, 13, 99 };
    int iarr[4] = { 3, 6, 9, 12 };

    printf("repro: %ld %ld %ld %ld\n",
           nr_call_checked((void*)nr_for_inside, 12, 0, "nr_for_inside"),
           nr_call_checked((void*)nr_nested_warm, 6, (long)(uintptr_t)arr, "nr_nested_warm"),
           nr_call_checked((void*)nr_nested_warm, 0, (long)(uintptr_t)arr, "nr_nested_warm_0"),
           nr_call_checked((void*)nr_sibling_fors_reuse, 4, 0, "nr_sibling_fors_reuse"));

    printf("no_frame: %ld\n", nr_call_checked((void*)nr_no_frame, 0, 0, "nr_no_frame"));

    printf("peak_vol: %ld %ld %ld %ld\n",
           nr_call_checked((void*)nr_peak_after_pop, 9, 5, "nr_peak_after_pop_pos"),
           nr_call_checked((void*)nr_peak_after_pop, -3, 7, "nr_peak_after_pop_mix"),
           nr_call_checked((void*)nr_volatile_nested_zero, 0, 0, "nr_volatile_nested_zero"),
           nr_call_checked((void*)nr_addr_taken_nested, 14, 0, "nr_addr_taken_nested"));

    printf("nested_for: %ld %ld\n",
           nr_call_checked((void*)nr_nested_fors, 5, 6, "nr_nested_fors"),
           nr_call_checked((void*)nr_nested_fors, 0, 4, "nr_nested_fors_0"));

    printf("shadow: %ld %ld\n",
           nr_call_checked((void*)nr_shadowing, 7, -11, "nr_shadowing_1"),
           nr_call_checked((void*)nr_shadowing, -3, 19, "nr_shadowing_2"));

    printf("goto: %ld %ld %ld %ld %ld %ld\n",
           nr_call_checked((void*)nr_goto_blocks, 0, 0, "nr_goto_0"),
           nr_call_checked((void*)nr_goto_blocks, 1, 0, "nr_goto_1"),
           nr_call_checked((void*)nr_goto_blocks, 2, 0, "nr_goto_2"),
           nr_call_checked((void*)nr_computed_goto, 0, 0, "nr_cg_0"),
           nr_call_checked((void*)nr_computed_goto, 1, 0, "nr_cg_1"),
           nr_call_checked((void*)nr_computed_goto, 2, 0, "nr_cg_2"));

    printf("switch:");
    for (int k = 0; k <= 7; k += 1)
    {
        printf(" %ld", nr_call_checked((void*)nr_switch_blocks, k, 13 + k, "nr_switch_blocks"));
    }
    printf("\n");

    printf("spill5: %ld %ld\n",
           nr_call_checked((void*)nr_more_than_5_concurrent, 7, (long)(uintptr_t)arr, "nr_more_than_5_concurrent"),
           nr_call_checked((void*)nr_more_than_5_concurrent, -1, (long)(uintptr_t)arr, "nr_more_than_5_concurrent_neg"));

    printf("setjmp_pt: %ld %ld %d\n",
           nr_call_checked((void*)nr_setjmp_volatile_nested, 17, 0, "nr_setjmp_volatile_nested"),
           nr_call_checked((void*)nr_pointee_nested_ptr, (long)(uintptr_t)iarr, 2, "nr_pointee_nested_ptr"),
           iarr[2]);

    printf("sub32: %ld %ld %ld\n",
           nr_call_checked((void*)nr_sub32_narrow, 300, 0, "nr_sub32_300"),
           nr_call_checked((void*)nr_sub32_narrow, -1, 0, "nr_sub32_neg1"),
           nr_call_checked((void*)nr_sub32_narrow, 0x180fe, 0, "nr_sub32_big"));

    printf("stmt_fp: %ld %.4f\n",
           nr_call_checked((void*)nr_stmt_expr_and_brace, 8, 0, "nr_stmt_expr_and_brace"),
           nr_nested_fp(7, 1.5));

    return 0;
}
