// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled ABI harness for src/samples/compiler/values/callee_save.c (#5302):
// verifies 16-byte stack alignment (movaps + snprintf("%f")) and exact preservation
// of all five SysV callee-saved registers (rbx, r12, r13, r14, r15) across every call.

#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct CsBig CsBig;
struct CsBig
{
    long v[6];
};

extern long cs_use0_big(void);
extern long cs_use0_med(void);
extern long cs_use1_big(long a);
extern long cs_use1_med(long a);
extern long cs_use2_big(long a, long b);
extern long cs_use2_med(long a, long b);
extern long cs_use3_big(long a, long b, long c);
extern long cs_use3_med(long a, long b, long c);
extern long cs_use4_big(long a, long b, long c, long d);
extern long cs_use5_big(long a, long b, long c, long d, long e);
extern long cs_nested_chain(long a, long b, long c, long d, long e);
extern long cs_large_frame_odd(long a, long b);
extern long cs_large_frame_even(long a);
extern long cs_multi_ret(long a, long b);
extern long cs_multi_ret_zero(void);
extern long cs_variadic_odd(int count, ...);
extern CsBig cs_sret_odd(long a, long b);
extern long cs_indirect_odd(long (*fp)(long, long), long a);
extern long cs_cmpxchg16b_zero(void);
extern long cs_cpuid_zero(void);
extern long cs_setjmp_trim(long a, long b);
extern long cs_borderline_mops(long a);
extern long cs_flushed_large_frame(long a, long b);
extern long cs_flushed_small_frame(long a);

__attribute__((noinline))
long cs_check_align_clobber(long x, double d)
{
    // Execute aligned 16-byte SSE movaps on a 16B-aligned stack slot: faults immediately if caller misaligned rsp!
    volatile double aligned_pair[2] __attribute__((aligned(16))) = { d, d + 1.25 };
    __asm__ volatile(
        "movaps %0, %%xmm0\n\t"
        "movaps %%xmm0, %0\n\t"
        : "+m"(aligned_pair)
        :
        : "xmm0", "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory");
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%.3f:%ld", aligned_pair[0] + aligned_pair[1], x);
    long s = x + (long)n;
    // Also force clang to clobber/preserve all 5 callee-saved regs inside this callee.
    __asm__ volatile("" : "+b"(s) : : "r12", "r13", "r14", "r15", "memory");
    return s ^ ((long)(unsigned char)buf[0] << 8);
}

__attribute__((noinline))
long cs_indirect_target(long a, long b)
{
    return cs_check_align_clobber(a * 5 - b * 3, (double)(a + b) * 0.25);
}

__attribute__((noinline))
void cs_do_longjmp(jmp_buf env, int code)
{
    longjmp(env, code);
}

// Call an arbitrary function pointer with 5 unique 64-bit canaries loaded into rbx, r12, r13, r14, r15
// and verify that every single callee-saved register returns bit-for-bit unchanged.
// Pin fn_ptr/can_ptr/after_ptr to caller-saved r10/r9/r11 so Clang never places them in rbx/r12..r15.
static const uint64_t cs_canaries[5] = {
    UINT64_C(0x1122334455667788),
    UINT64_C(0x2233445566778899),
    UINT64_C(0x33445566778899aa),
    UINT64_C(0x445566778899aabb),
    UINT64_C(0x5566778899aabbcc),
};

__attribute__((noinline))
static long cs_invoke_checked(void* fn, long a0, long a1, long a2, long a3, long a4, const char* tag)
{
    uint64_t after[5] = { 0, 0, 0, 0, 0 };
    long ret = 0;
    register long r_rdi __asm__("rdi") = a0;
    register long r_rsi __asm__("rsi") = a1;
    register long r_rdx __asm__("rdx") = a2;
    register long r_rcx __asm__("rcx") = a3;
    register long r_r8 __asm__("r8") = a4;
    register const uint64_t* r_r9 __asm__("r9") = cs_canaries;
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
        : "=a"(ret), "+r"(r_rdi), "+r"(r_rsi), "+r"(r_rdx), "+r"(r_rcx), "+r"(r_r8), "+r"(r_r9), "+r"(r_r10), "+r"(r_r11)
        :
        : "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "cc", "memory");
    static const char* const rnames[5] = { "rbx", "r12", "r13", "r14", "r15" };
    for (int i = 0; i < 5; i += 1)
    {
        if (after[i] != cs_canaries[i])
        {
            fprintf(stderr, "FAIL %s: %s clobbered (expected 0x%016lx, got 0x%016lx)\n",
                    tag, rnames[i], (unsigned long)cs_canaries[i], (unsigned long)after[i]);
            exit(1);
        }
    }
    return ret;
}

static long cs_wrap_variadic(long a, long b)
{
    return cs_variadic_odd(3, a, 1.5, b, 2.75, a + b, 3.125);
}

int main(void)
{
    CsBig big = { { 0, 0, 0, 0, 0, 0 } };
    printf("u0 %ld %ld\n",
           cs_invoke_checked((void*)cs_use0_big, 0, 0, 0, 0, 0, "cs_use0_big"),
           cs_invoke_checked((void*)cs_use0_med, 0, 0, 0, 0, 0, "cs_use0_med"));
    printf("u1 %ld %ld\n",
           cs_invoke_checked((void*)cs_use1_big, 13, 0, 0, 0, 0, "cs_use1_big"),
           cs_invoke_checked((void*)cs_use1_med, -7, 0, 0, 0, 0, "cs_use1_med"));
    printf("u2 %ld %ld\n",
           cs_invoke_checked((void*)cs_use2_big, 19, -5, 0, 0, 0, "cs_use2_big"),
           cs_invoke_checked((void*)cs_use2_med, 23, 11, 0, 0, 0, "cs_use2_med"));
    printf("u3 %ld %ld\n",
           cs_invoke_checked((void*)cs_use3_big, 3, 5, 7, 0, 0, "cs_use3_big"),
           cs_invoke_checked((void*)cs_use3_med, -2, 9, 4, 0, 0, "cs_use3_med"));
    printf("u4 %ld\n",
           cs_invoke_checked((void*)cs_use4_big, 2, 4, 6, 8, 0, "cs_use4_big"));
    printf("u5 %ld\n",
           cs_invoke_checked((void*)cs_use5_big, 1, 2, 3, 4, 5, "cs_use5_big"));
    printf("chain %ld\n",
           cs_invoke_checked((void*)cs_nested_chain, 7, -3, 11, 5, 13, "cs_nested_chain"));
    printf("lframe %ld %ld\n",
           cs_invoke_checked((void*)cs_large_frame_odd, 42, -17, 0, 0, 0, "cs_large_frame_odd"),
           cs_invoke_checked((void*)cs_large_frame_even, 99, 0, 0, 0, 0, "cs_large_frame_even"));
    printf("mret %ld %ld %ld %ld %ld %ld %ld\n",
           cs_invoke_checked((void*)cs_multi_ret, -3, 7, 0, 0, 0, "cs_multi_ret_neg"),
           cs_invoke_checked((void*)cs_multi_ret, 4, 9, 0, 0, 0, "cs_multi_ret_0"),
           cs_invoke_checked((void*)cs_multi_ret, 5, 9, 0, 0, 0, "cs_multi_ret_1"),
           cs_invoke_checked((void*)cs_multi_ret, 6, 20, 0, 0, 0, "cs_multi_ret_2hi"),
           cs_invoke_checked((void*)cs_multi_ret, 6, 3, 0, 0, 0, "cs_multi_ret_2lo"),
           cs_invoke_checked((void*)cs_multi_ret, 7, 11, 0, 0, 0, "cs_multi_ret_3"),
           cs_invoke_checked((void*)cs_multi_ret_zero, 0, 0, 0, 0, 0, "cs_multi_ret_zero"));
    (void)cs_invoke_checked((void*)cs_sret_odd, (long)(uintptr_t)&big, 21, 34, 0, 0, "cs_sret_odd");
    printf("special %ld %ld %ld\n",
           cs_invoke_checked((void*)cs_wrap_variadic, 15, -9, 0, 0, 0, "cs_variadic_odd"),
           big.v[0] ^ big.v[1] ^ big.v[2] ^ big.v[3] ^ big.v[4] ^ big.v[5],
           cs_invoke_checked((void*)cs_indirect_odd, (long)(uintptr_t)cs_indirect_target, 12, 0, 0, 0, "cs_indirect_odd"));
    printf("raw %ld %ld %ld\n",
           cs_invoke_checked((void*)cs_cmpxchg16b_zero, 0, 0, 0, 0, 0, "cs_cmpxchg16b_zero"),
           cs_invoke_checked((void*)cs_cpuid_zero, 0, 0, 0, 0, 0, "cs_cpuid_zero"),
           cs_invoke_checked((void*)cs_setjmp_trim, 31, -13, 0, 0, 0, "cs_setjmp_trim"));
    printf("flush %ld %ld %ld\n",
           cs_invoke_checked((void*)cs_borderline_mops, 17, 0, 0, 0, 0, "cs_borderline_mops"),
           cs_invoke_checked((void*)cs_flushed_large_frame, 29, -41, 0, 0, 0, "cs_flushed_large_frame"),
           cs_invoke_checked((void*)cs_flushed_small_frame, 53, 0, 0, 0, 0, "cs_flushed_small_frame"));
    return 0;
}
