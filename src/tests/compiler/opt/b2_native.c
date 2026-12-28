// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs the generated functions of wf_opt_b2_test --exec as native code (#6125). Each goes through K-Emit and the encoder as
// well, is called with the inputs that the interpreters get, and has to do what the IR says: the same result, the same output
// and the same globals, with every register back that a call keeps. tests/compiler/opt/b2.c includes this file.
//
// All of it is one block of memory where Linux puts it, under 2 GB, so that every PC-relative operand reaches:
//
//   ways out, code | constants | - | stack | - | globals
//
// The globals lie as the interpreters lay them out, from the same address on: each has pages of its own, and one behind them
// that can't be read. So a pointer is the same number in all three runs. A way out is a call to a function outside, such as
// printf's stand-in; it fills every register that the call may change.
//
// b2n_open maps the block, b2n_build compiles the module into it, and b2n_run forks a child that runs functions one after the
// other, as IR and as native code, and compares. A new process for each input, or word from one for each, would take several
// times as long as the runs. The child says where it is in memory that both share, so that after a crash the parent can name the
// function and its arguments, and starts another child behind it.
//
// Every function is compiled for two targets, the one with BMI and BMI2 and baseline x86-64, and runs as the second where that
// code is another. b2n_refusals counts the functions without code, by reason, and b2n_faults plants mistakes in the code.
// One whose vector registers hold nothing but values of 32 and 64 bytes is compiled once more, with other registers than K-RA
// chose (b2n_swap_banks): K-Emit then has to move parameters and arguments that otherwise stay where they are.
//
// The vector registers are filled whole before a run. At each call to a way out and at the return, xmm0 to xmm15 must have their
// upper halves clear if the function writes to one of them (b2n_dirties), and otherwise as they were (b2n_judge_uppers). One whose
// lower half an AVX instruction has written may be clear there too: it clears the rest of its result's register.
//
// Two of the globals are thread-local, and one of these is from outside (b2n_thread). The functions named clang_... are IR for the
// interpreters and compiled by clang here, so that arguments and results of 32 and 64 bytes meet another compiler's.
#pragma once

#include <cpuid.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <buster/compiler/opt/x86_64/enc.c>
#include <buster/compiler/opt/x86_64/emit.c>

#define BUSTER_B2N_PAGE UINT32_C(4096)
#define BUSTER_B2N_TEXT_CAP (UINT32_C(96) << 20)
#define BUSTER_B2N_CONST_CAP (UINT32_C(4) << 20)
#define BUSTER_B2N_STACK_CAP (UINT32_C(1) << 20)
#define BUSTER_B2N_GLOBAL_CAP (UINT32_C(1) << 20)
#define BUSTER_B2N_CONSTS_AT BUSTER_B2N_TEXT_CAP
#define BUSTER_B2N_STACK_AT (BUSTER_B2N_CONSTS_AT + BUSTER_B2N_CONST_CAP + BUSTER_B2N_PAGE)
#define BUSTER_B2N_GLOBALS_AT (BUSTER_B2N_STACK_AT + BUSTER_B2N_STACK_CAP + BUSTER_B2N_PAGE)
#define BUSTER_B2N_BLOCK (BUSTER_B2N_GLOBALS_AT + BUSTER_B2N_GLOBAL_CAP)
#define BUSTER_B2N_WAY_BYTES 32u
#define BUSTER_B2N_OP_CAP (UINT32_C(1) << 18)
#define BUSTER_B2N_RELOC_CAP (UINT32_C(3) << 20)
#define BUSTER_B2N_SECONDS 2   // of processor time for one function, which takes milliseconds: a wrong branch may never end
#define BUSTER_B2N_CRASHES 8u  // after so many a run stops: they cost seconds, and say the same
#define BUSTER_B2N_DIRTY 4096u // bytes under the stack pointer that hold garbage at a call

// What no type says: the bits above a narrow argument, and the registers that hold none.
#define BUSTER_B2N_GARBAGE UINT64_C(0xA5A5A5A5A5A5A5A5)
#define BUSTER_B2N_UPPER 0x5Au // the vector registers' bytes that hold no argument
#define BUSTER_B2N_MXCSR UINT32_C(0x1F80)
#define BUSTER_B2N_X87_CONTROL UINT16_C(0x037F)
#define BUSTER_B2N_NO_SHA "SHA instructions, which this processor lacks"
#define BUSTER_B2N_NO_AVX512 "AVX-512 instructions, which this processor lacks"

enum B2nTarget
{
    B2N_TARGET_FULL,
    B2N_TARGET_BASELINE,
    B2N_TARGET_SWAPPED, // the first with other vector registers
    B2N_TARGETS,
};

// ---------------------------------------------------------------------------
// 1. A call, and the ways out
// ---------------------------------------------------------------------------

// The registers at a call and what is in them after it, where b2n_enter has the offsets.
typedef struct B2nCall B2nCall;
struct B2nCall
{
    uint64_t gpr[16]; // by the register's number; rsp's is below
    uint64_t target;
    uint64_t rsp;
    uint8_t st0[16];
    uint64_t wants_st0;
    uint8_t x87[32]; // fnstenv's 28 bytes, once st0 is off the stack
    uint32_t mxcsr;
    uint32_t pad0;
    uint64_t flags;
    uint64_t own_rsp;
    uint8_t pad1[32];
    uint8_t zmm[32][64];
};
_Static_assert(offsetof(B2nCall, target) == 128u && offsetof(B2nCall, rsp) == 136u && offsetof(B2nCall, st0) == 144u && offsetof(B2nCall, wants_st0) == 160u &&
                   offsetof(B2nCall, x87) == 168u && offsetof(B2nCall, mxcsr) == 200u && offsetof(B2nCall, flags) == 208u && offsetof(B2nCall, own_rsp) == 216u &&
                   offsetof(B2nCall, zmm) == 256u,
               "b2n_enter's offsets");

__attribute__((used)) static B2nCall* b2n_current; // the call that b2n_enter is in
__attribute__((used)) static uint64_t b2n_back;    // where b2n_outside goes back to
__attribute__((used)) static uint64_t b2n_back_wide; // and b2n_outside_wide
__attribute__((used)) static const uint8_t b2n_upper = BUSTER_B2N_UPPER;
__attribute__((used)) static const uint64_t b2n_upper_q = UINT64_C(0x5A5A5A5A5A5A5A5A);
__attribute__((used)) static uint8_t b2n_upper_masks[3]; // at a way out: the quarters of every one of xmm0 to xmm15 that are as they were, clear, and either
__attribute__((used)) static uint8_t b2n_saved_ymm[16][32]; // for b2n_outside_v3 on CPUs without AVX-512

// Calls TARGET on the stack RSP with the registers in CALL, and leaves there what it finds after.
__attribute__((naked, noinline, used)) static void b2n_enter(B2nCall* call)
{
    __asm__("pushq %rbx\n"
            "pushq %rbp\n"
            "pushq %r12\n"
            "pushq %r13\n"
            "pushq %r14\n"
            "pushq %r15\n"
            "movq %rdi, b2n_current(%rip)\n"
            "movq %rsp, 216(%rdi)\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
            "vmovdqu64 256+64*\\k(%rdi), %zmm\\k\n"
            ".endr\n"
            "movabsq $0xA5A5A5A5A5A5A5A5, %rcx\n" // no mask is an argument
            ".irp k,0,1,2,3,4,5,6,7\n"
            "kmovq %rcx, %k\\k\n"
            ".endr\n"
            "ldmxcsr 200(%rdi)\n"
            "movq 136(%rdi), %rsp\n"
            "movq 0(%rdi), %rax\n"
            "movq 8(%rdi), %rcx\n"
            "movq 16(%rdi), %rdx\n"
            "movq 24(%rdi), %rbx\n"
            "movq 40(%rdi), %rbp\n"
            "movq 48(%rdi), %rsi\n"
            "movq 128(%rdi), %r11\n"
            ".irp k,8,9,10,12,13,14,15\n"
            "movq 8*\\k(%rdi), %r\\k\n"
            ".endr\n"
            "movq 56(%rdi), %rdi\n"
            "callq *%r11\n"
            "movq b2n_current(%rip), %r11\n"
            "movq %rax, 0(%r11)\n"
            "movq %rdx, 16(%r11)\n"
            "movq %rbx, 24(%r11)\n"
            "movq %rbp, 40(%r11)\n"
            "movq %rsp, 136(%r11)\n"
            ".irp k,12,13,14,15\n"
            "movq %r\\k, 8*\\k(%r11)\n"
            ".endr\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
            "vmovdqu64 %zmm\\k, 256+64*\\k(%r11)\n"
            ".endr\n"
            "vzeroupper\n"
            "movq 216(%r11), %rsp\n"
            "pushfq\n"
            "popq 208(%r11)\n"
            "cld\n"
            "stmxcsr 200(%r11)\n"
            "cmpq $0, 160(%r11)\n"
            "je 1f\n"
            "fstpt 144(%r11)\n"
            "1:\n"
            "fnstenv 168(%r11)\n"
            "fninit\n"
            "popq %r15\n"
            "popq %r14\n"
            "popq %r13\n"
            "popq %r12\n"
            "popq %rbp\n"
            "popq %rbx\n"
            "retq\n");
}

// Same as b2n_enter using AVX2 registers alone (ymm0..ymm15), for CPUs without AVX-512.
__attribute__((naked, noinline, used)) static void b2n_enter_v3(B2nCall* call)
{
    __asm__("pushq %rbx\n"
            "pushq %rbp\n"
            "pushq %r12\n"
            "pushq %r13\n"
            "pushq %r14\n"
            "pushq %r15\n"
            "movq %rdi, b2n_current(%rip)\n"
            "movq %rsp, 216(%rdi)\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
            "vmovdqu 256+64*\\k(%rdi), %ymm\\k\n"
            ".endr\n"
            "ldmxcsr 200(%rdi)\n"
            "movq 136(%rdi), %rsp\n"
            "movq 0(%rdi), %rax\n"
            "movq 8(%rdi), %rcx\n"
            "movq 16(%rdi), %rdx\n"
            "movq 24(%rdi), %rbx\n"
            "movq 40(%rdi), %rbp\n"
            "movq 48(%rdi), %rsi\n"
            "movq 128(%rdi), %r11\n"
            ".irp k,8,9,10,12,13,14,15\n"
            "movq 8*\\k(%rdi), %r\\k\n"
            ".endr\n"
            "movq 56(%rdi), %rdi\n"
            "callq *%r11\n"
            "movq b2n_current(%rip), %r11\n"
            "movq %rax, 0(%r11)\n"
            "movq %rdx, 16(%r11)\n"
            "movq %rbx, 24(%r11)\n"
            "movq %rbp, 40(%r11)\n"
            "movq %rsp, 136(%r11)\n"
            ".irp k,12,13,14,15\n"
            "movq %r\\k, 8*\\k(%r11)\n"
            ".endr\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
            "vmovdqu %ymm\\k, 256+64*\\k(%r11)\n"
            ".endr\n"
            "vzeroupper\n"
            "movq 216(%r11), %rsp\n"
            "pushfq\n"
            "popq 208(%r11)\n"
            "cld\n"
            "stmxcsr 200(%r11)\n"
            "cmpq $0, 160(%r11)\n"
            "je 1f\n"
            "fstpt 144(%r11)\n"
            "1:\n"
            "fnstenv 168(%r11)\n"
            "fninit\n"
            "popq %r15\n"
            "popq %r14\n"
            "popq %r13\n"
            "popq %r12\n"
            "popq %rbp\n"
            "popq %rbx\n"
            "retq\n");
}

// Looks at the upper halves of xmm0 to xmm15 before the call that b2n_outside makes, once it is made.
__attribute__((used, noinline)) static void b2n_note_call(void);

// Calls r11, whose arguments in memory stay where they are, since its return address takes the place of the one here. Then it
// fills what a call may change and returns nothing in: all but rax, rdx and the low halves of xmm0 and xmm1.
__attribute__((naked, noinline, used)) static void b2n_outside(void)
{
    __asm__("popq b2n_back(%rip)\n"
            "vpbroadcastb b2n_upper(%rip), %zmm16\n"
            "kxnorw %k2, %k2, %k2\n"
            "kxnorw %k3, %k3, %k3\n"
            "kxnorw %k6, %k6, %k6\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
            "vpcmpeqq %zmm16, %zmm\\k, %k4\n"
            "vptestnmq %zmm\\k, %zmm\\k, %k5\n"
            "kandw %k4, %k2, %k2\n"
            "kandw %k5, %k3, %k3\n"
            "korw %k4, %k5, %k5\n"
            "kandw %k5, %k6, %k6\n"
            ".endr\n"
            "kmovb %k2, b2n_upper_masks(%rip)\n"
            "kmovb %k3, 1+b2n_upper_masks(%rip)\n"
            "kmovb %k6, 2+b2n_upper_masks(%rip)\n"
            "callq *%r11\n"
            "subq $64, %rsp\n"
            "movq %rax, (%rsp)\n"
            "movq %rdx, 8(%rsp)\n"
            "movups %xmm0, 16(%rsp)\n"
            "movups %xmm1, 32(%rsp)\n"
            "callq b2n_note_call\n"
            "movabsq $0x5A5A5A5A5A5A5A5A, %rcx\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
            "vpbroadcastq %rcx, %zmm\\k\n"
            ".endr\n"
            "movq (%rsp), %rax\n"
            "movq 8(%rsp), %rdx\n"
            "movups 16(%rsp), %xmm0\n" // which leaves the upper halves
            "movups 32(%rsp), %xmm1\n"
            "addq $64, %rsp\n"
            "movq %rcx, %rsi\n"
            "movq %rcx, %rdi\n"
            ".irp k,8,9,10,11\n"
            "movq %rcx, %r\\k\n"
            ".endr\n"
            ".irp k,0,1,2,3,4,5,6,7\n"
            "kmovq %rcx, %k\\k\n"
            ".endr\n"
            "pushq b2n_back(%rip)\n"
            "retq\n");
}

// Same as b2n_outside using AVX2 alone (ymm0..ymm15), for CPUs without AVX-512.
__attribute__((naked, noinline, used)) static void b2n_outside_v3(void)
{
    __asm__("popq b2n_back(%rip)\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
            "vmovdqu %ymm\\k, 32*\\k+b2n_saved_ymm(%rip)\n"
            ".endr\n"
            "callq *%r11\n"
            "subq $64, %rsp\n"
            "movq %rax, (%rsp)\n"
            "movq %rdx, 8(%rsp)\n"
            "movups %xmm0, 16(%rsp)\n"
            "movups %xmm1, 32(%rsp)\n"
            "callq b2n_note_call\n"
            "movabsq $0x5A5A5A5A5A5A5A5A, %rcx\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
            "vpbroadcastq b2n_upper_q(%rip), %ymm\\k\n"
            ".endr\n"
            "movq (%rsp), %rax\n"
            "movq 8(%rsp), %rdx\n"
            "movups 16(%rsp), %xmm0\n"
            "movups 32(%rsp), %xmm1\n"
            "addq $64, %rsp\n"
            "movq %rcx, %rsi\n"
            "movq %rcx, %rdi\n"
            ".irp k,8,9,10,11\n"
            "movq %rcx, %r\\k\n"
            ".endr\n"
            "pushq b2n_back(%rip)\n"
            "retq\n");
}

// The same for a function that takes or returns more than 16 bytes in a register: it leaves all of zmm0, and asks nothing about the
// upper halves at the call.
__attribute__((naked, noinline, used)) static void b2n_outside_wide(void)
{
    __asm__("popq b2n_back_wide(%rip)\n"
            "callq *%r11\n"
            "movabsq $0x5A5A5A5A5A5A5A5A, %rcx\n"
            ".irp k,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
            "vpbroadcastq %rcx, %zmm\\k\n"
            ".endr\n"
            "movq %rcx, %rsi\n"
            "movq %rcx, %rdi\n"
            ".irp k,8,9,10,11\n"
            "movq %rcx, %r\\k\n"
            ".endr\n"
            ".irp k,0,1,2,3,4,5,6,7\n"
            "kmovq %rcx, %k\\k\n"
            ".endr\n"
            "pushq b2n_back_wide(%rip)\n"
            "retq\n");
}

// Same as b2n_outside_wide using AVX2 alone (ymm0..ymm15), for CPUs without AVX-512.
__attribute__((naked, noinline, used)) static void b2n_outside_wide_v3(void)
{
    __asm__("popq b2n_back_wide(%rip)\n"
            "callq *%r11\n"
            "movabsq $0x5A5A5A5A5A5A5A5A, %rcx\n"
            ".irp k,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
            "vpbroadcastq b2n_upper_q(%rip), %ymm\\k\n"
            ".endr\n"
            "movq %rcx, %rsi\n"
            "movq %rcx, %rdi\n"
            ".irp k,8,9,10,11\n"
            "movq %rcx, %r\\k\n"
            ".endr\n"
            "pushq b2n_back_wide(%rip)\n"
            "retq\n");
}

static WfInterpState* b2n_printing; // whose output printf's stand-in adds to

static __attribute__((format(printf, 1, 2))) int b2n_printf(const char* format, ...)
{
    char text[512];
    va_list ap;
    va_start(ap, format);
    const int n = vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    wf_interp_out_append(b2n_printing, false, text, n < 0 ? 0u : (size_t)n);
    return n;
}

static uint64_t b2n_strlen(const char* s)
{
    return strlen(s);
}

static void* b2n_memcpy(void* to, const void* from, uint64_t n)
{
    return memcpy(to, from, n);
}

static void* b2n_memmove(void* to, const void* from, uint64_t n)
{
    return memmove(to, from, n);
}

static void* b2n_memset(void* to, int byte, uint64_t n)
{
    return memset(to, byte, n);
}

static __int128_t b2n_divti3(__int128_t a, __int128_t b)
{
    return a / b;
}

static __uint128_t b2n_udivti3(__uint128_t a, __uint128_t b)
{
    return a / b;
}

static __int128_t b2n_modti3(__int128_t a, __int128_t b)
{
    return a % b;
}

static __uint128_t b2n_umodti3(__uint128_t a, __uint128_t b)
{
    return a % b;
}

#define BUSTER_B2N_CONVERSION(name, from, to) \
    static to b2n_##name(from a) \
    { \
        return (to)a; \
    }
BUSTER_B2N_CONVERSION(floattisf, __int128_t, float)
BUSTER_B2N_CONVERSION(floattidf, __int128_t, double)
BUSTER_B2N_CONVERSION(floattixf, __int128_t, long double)
BUSTER_B2N_CONVERSION(floatuntisf, __uint128_t, float)
BUSTER_B2N_CONVERSION(floatuntidf, __uint128_t, double)
BUSTER_B2N_CONVERSION(floatuntixf, __uint128_t, long double)
BUSTER_B2N_CONVERSION(fixsfti, float, __int128_t)
BUSTER_B2N_CONVERSION(fixdfti, double, __int128_t)
BUSTER_B2N_CONVERSION(fixxfti, long double, __int128_t)
BUSTER_B2N_CONVERSION(fixunssfti, float, __uint128_t)
BUSTER_B2N_CONVERSION(fixunsdfti, double, __uint128_t)
BUSTER_B2N_CONVERSION(fixunsxfti, long double, __uint128_t)
#undef BUSTER_B2N_CONVERSION

// The functions outside: K-Emit's helpers by their number, then those that the module declares.
// Functions as clang compiles them, whose IR tests/compiler/opt/b2_exec_wide.c has under the same names: PICK gives X or Y, as
// K says, and writes the other one to OUT; STACKED has more vectors than registers for them, and gives one of all; THROUGH
// calls the code at F with its vectors the other way round.
typedef long long B2nV256 __attribute__((__vector_size__(32), __aligned__(32)));
typedef long long B2nV512 __attribute__((__vector_size__(64), __aligned__(64)));
#define BUSTER_B2N_CLANG(bits, target_name) \
    __attribute__((noinline, target(target_name))) static B2nV##bits b2n_clang_pick_##bits(B2nV##bits* out, B2nV##bits x, int32_t k, double d, B2nV##bits y) \
    { \
        *out = k < 5 ? y : x; \
        ((double*)out)[0] = d > 0.0 ? d : ((double*)out)[0]; \
        return k < 5 ? x : y; \
    } \
    __attribute__((noinline, target(target_name))) static B2nV##bits b2n_clang_stacked_##bits(B2nV##bits a, int64_t s0, B2nV##bits b, B2nV##bits c, B2nV##bits d, B2nV##bits e, \
                                                                                                 B2nV##bits f, double s1, B2nV##bits g, B2nV##bits h, B2nV##bits i, int32_t k) \
    { \
        const B2nV##bits all[9] = { a, b, c, d, e, f, g, h, i }; \
        return all[((uint64_t)k + (uint64_t)s0 + (s1 > 0.0 ? 1u : 0u)) % 9u]; \
    } \
    __attribute__((noinline, target(target_name))) static B2nV##bits b2n_clang_through_##bits(uint64_t code, B2nV##bits a, B2nV##bits b, int32_t k) \
    { \
        return ((B2nV##bits(*)(B2nV##bits, int32_t, B2nV##bits))(uintptr_t)code)(b, k, a); \
    }
BUSTER_B2N_CLANG(256, "avx2")
BUSTER_B2N_CLANG(512, "avx512f")

#define BUSTER_B2N_WAY(name) (uintptr_t)(void*)b2n_##name
enum B2nWay
{
    B2N_WAY_PRINTF = WF_EMIT_FN_COUNT,
    B2N_WAY_STRLEN,
    B2N_WAY_CLANG, // from here on, by b2n_clang_names
    B2N_WAYS = B2N_WAY_CLANG + 6,
};
static const char* const b2n_clang_names[B2N_WAYS - B2N_WAY_CLANG] = {
    "clang_pick_v256", "clang_stacked_v256", "clang_through_v256", "clang_pick_v512", "clang_stacked_v512", "clang_through_v512",
};

static uintptr_t b2n_way(uint32_t k)
{
    const uintptr_t ways[B2N_WAYS] = {
        [WF_EMIT_FN_MEMCPY] = BUSTER_B2N_WAY(memcpy),
        [WF_EMIT_FN_MEMMOVE] = BUSTER_B2N_WAY(memmove),
        [WF_EMIT_FN_MEMSET] = BUSTER_B2N_WAY(memset),
        [WF_EMIT_FN_DIVTI3] = BUSTER_B2N_WAY(divti3),
        [WF_EMIT_FN_UDIVTI3] = BUSTER_B2N_WAY(udivti3),
        [WF_EMIT_FN_MODTI3] = BUSTER_B2N_WAY(modti3),
        [WF_EMIT_FN_UMODTI3] = BUSTER_B2N_WAY(umodti3),
        [WF_EMIT_FN_FLOATTISF] = BUSTER_B2N_WAY(floattisf),
        [WF_EMIT_FN_FLOATTIDF] = BUSTER_B2N_WAY(floattidf),
        [WF_EMIT_FN_FLOATTIXF] = BUSTER_B2N_WAY(floattixf),
        [WF_EMIT_FN_FLOATUNTISF] = BUSTER_B2N_WAY(floatuntisf),
        [WF_EMIT_FN_FLOATUNTIDF] = BUSTER_B2N_WAY(floatuntidf),
        [WF_EMIT_FN_FLOATUNTIXF] = BUSTER_B2N_WAY(floatuntixf),
        [WF_EMIT_FN_FIXSFTI] = BUSTER_B2N_WAY(fixsfti),
        [WF_EMIT_FN_FIXDFTI] = BUSTER_B2N_WAY(fixdfti),
        [WF_EMIT_FN_FIXXFTI] = BUSTER_B2N_WAY(fixxfti),
        [WF_EMIT_FN_FIXUNSSFTI] = BUSTER_B2N_WAY(fixunssfti),
        [WF_EMIT_FN_FIXUNSDFTI] = BUSTER_B2N_WAY(fixunsdfti),
        [WF_EMIT_FN_FIXUNSXFTI] = BUSTER_B2N_WAY(fixunsxfti),
        [B2N_WAY_PRINTF] = BUSTER_B2N_WAY(printf),
        [B2N_WAY_STRLEN] = BUSTER_B2N_WAY(strlen),
        [B2N_WAY_CLANG] = BUSTER_B2N_WAY(clang_pick_256),
        [B2N_WAY_CLANG + 1] = BUSTER_B2N_WAY(clang_stacked_256),
        [B2N_WAY_CLANG + 2] = BUSTER_B2N_WAY(clang_through_256),
        [B2N_WAY_CLANG + 3] = BUSTER_B2N_WAY(clang_pick_512),
        [B2N_WAY_CLANG + 4] = BUSTER_B2N_WAY(clang_stacked_512),
        [B2N_WAY_CLANG + 5] = BUSTER_B2N_WAY(clang_through_512),
    };
    return ways[k];
}

// The module's thread-local objects, by name, which this thread has here and the other globals have in the block: the first is the
// module's own, and the second is compiled as one from outside. What a run sees there is copied in, and what it leaves back.
#define BUSTER_B2N_THREAD_BYTES 256u
static const char* const b2n_thread_names[2] = { "tls_own", "tls_outside" };
static _Thread_local uint8_t b2n_thread[2][BUSTER_B2N_THREAD_BYTES] __attribute__((aligned(64)));

// Where object K is from the thread pointer, as a linker or a loader would say it.
static int64_t b2n_thread_offset(uint32_t k)
{
    return (int64_t)((uintptr_t)b2n_thread[k] - (uintptr_t)__builtin_thread_pointer());
}

// ---------------------------------------------------------------------------
// 2. The block
// ---------------------------------------------------------------------------

// What became of a function.
enum B2nVerdict
{
    B2N_MATCHES,
    B2N_DIFFERS,   // the result, the output or a global
    B2N_REGISTERS, // a register or a mode that a call keeps
    B2N_OUTSIDE,   // a byte beside a global
    B2N_CRASHES,
    B2N_VERDICTS,
};

// Where the child is, for the parent.
typedef struct B2nShared B2nShared;
struct B2nShared
{
    uint64_t runs;
    uint32_t at; // the case
    uint32_t target;
    uint32_t argc;
    __uint128_t args[BUSTER_B2X_ARG_CAP];
    uint32_t counts[B2N_VERDICTS];
    bool done;
};

// One of the encoder's relocations, whose symbol may have no address yet.
typedef struct B2nReloc B2nReloc;
struct B2nReloc
{
    uint32_t target;
    uint32_t func;
    uint32_t at; // in the block
    uint32_t sym;
    int32_t addend;
    uint32_t type;
};

typedef struct B2nFunc B2nFunc;
struct B2nFunc
{
    const char* refused; // why there is no code, or NULL
    uint32_t at;         // in the block
    uint32_t bytes;
    uint32_t code;       // of them, up to the tables of its switches
    uint32_t consts_at;
    bool first;          // there is only the first target's code, which b2n_code gives
    bool same;           // the first target's code is the same
    bool is_signed;      // a result narrower than 32 bits is extended with its sign
    bool dirties;        // it writes to an upper half of xmm0 to xmm15 (b2n_dirties)
    bool may_clear;      // or something it may call does
    bool narrows;        // it, or something it may call, has an AVX instruction that writes less, which clears the upper half
    bool zeroes;         // it has a vzeroupper
    uint32_t wide_slots; // how many spill slots of more than 16 bytes lie at rsp, or 0 if anything else may
};

typedef struct B2nNative B2nNative;
struct B2nNative
{
    B2xSuite suite;
    uint8_t* block;
    B2nShared* shared;
    B2nFunc* funcs[B2N_TARGETS]; // one a function of the module
    B2nReloc* relocs;
    WfOptIrArena enc_arena;
    WfOptEncWork enc;
    uint32_t reloc_count;
    uint32_t text_used;
    uint32_t consts_used;
    uint8_t* beside;              // for each function, whether it is a twin with wide values
    uint32_t* by_place;           // the functions with code as TARGET * func_count + FUNC, in the order that they lie in
    uint32_t placed;
    uint32_t gotos;               // the codes in which b2n_check_gotos found the jumps right
    uint32_t thread_syms[2];      // the thread-local objects' symbols
    WfInterpObj* thread_objs[2];  // and their bytes in the block, or NULL
    bool has_sha;                 // this processor
    bool has_avx512;              // x86-64-v4 + OS AVX-512 state
    bool has_avx512vbmi;          // AVX-512VBMI (vpermi2b)
    bool has_avx512vbmi2;         // AVX-512VBMI2 (vpcompressb/w, vpexpandb/w)
    uint32_t running;             // the function that the harness called
    const char* uppers_wrong;     // what was wrong with the upper halves first in this run, or NULL
};
static B2nNative* b2n_running; // the child's

// Function FI's code that is called in a run for TARGET.
static B2nFunc* b2n_code(const B2nNative* n, uint32_t target, uint32_t fi)
{
    return &n->funcs[n->funcs[target][fi].first ? (uint32_t)B2N_TARGET_FULL : target][fi];
}

// A mistake to plant in a function's code, to see that a run finds it.
enum B2nPlant
{
    B2N_PLANT_NONE,
    B2N_PLANT_OPERATION, // a SUB for an ADD
    B2N_PLANT_REGISTER,  // rbx doesn't come back
    B2N_PLANT_BESIDE,    // a store right behind a global
    B2N_PLANT_PAGE,      // a store to the page behind it
    B2N_PLANT_UNCLEARED, // no vzeroupper before any return
    B2N_PLANT_CLEARED,   // one before each return of a function that needs none
    B2N_PLANT_SLOT,      // a wide spill slot that is another one
    B2N_PLANT_HALF,      // 16 bytes stored to one
    B2N_PLANT_VECTOR,    // a SUB for an ADD of vectors
    B2N_PLANT_LOWER,     // the lower half of a vector for the upper one
    B2N_PLANT_THIRD,     // a vector operation's result in its first operand's register
    B2N_PLANT_CONSTANT,  // half of a wide constant
    B2N_PLANT_MASK,      // an operation by another mask register
    B2N_PLANT_UNMASKED,  // or by none
    B2N_PLANT_TEST,      // whether every set lane is active instead of every active one set
    B2N_PLANT_ORDER,     // another order of a comparison
    B2N_PLANT_LANES,     // no move of a gather's or a scatter's mask to k7
    B2N_PLANT_ZEROS,     // a gather over what its register had
    B2N_PLANT_SCALE,     // another scale of a gather's or a scatter's index
    B2N_PLANT_FORM,      // vfmadd231 for 213, vpermi2 for vpermt2, and the other way round
    B2N_PLANT_SIGN,      // a conversion for the other kind of integers
    B2N_PLANT_APART,     // a fused operation's or a permute's result outside the register that it is written over, which K-Emit refuses
    B2N_PLANT_NUMBER,    // or such an operation over an operand that no instruction writes over
    B2N_PLANTS,
};

static bool b2n_store_to_global(const WfOptPhysMop* m)
{
    return m->op == WF_MOP2_STORE && (m->flags & (BUSTER_WF_PMOP_F_MEM_RIP | BUSTER_WF_PMOP_F_MEM_FRAME)) == BUSTER_WF_PMOP_F_MEM_RIP && (uint32_t)m->imm32 < BUSTER_WF_EMIT_SYM_GOTTPOFF;
}

// Whether FN has a value of 32 or 64 bytes, and none of up to 16 in a vector register.
static bool b2n_only_wide(const WfOptFunc* fn)
{
    bool any = false;
    bool only = true;
    for (uint32_t i = 0u; i < fn->inst_count + fn->home_count && only; i += 1u)
    {
        const uint8_t ty = i < fn->inst_count ? fn->insts[i].ty : fn->home_tys[i - fn->inst_count];
        any = any || wf_ir_type_is_wide_vec(ty);
        only = ty == WF_IR_TY_VOID || wf_b2_type_rclass(ty) != WF_B2_RC_XMM || wf_ir_type_is_wide_vec(ty);
    }
    return any && only;
}

// Changes each of xmm1 to xmm15 in the operations of B2 for the register 16 above it, and the other way round. A call's result comes
// in xmm0, and where its arguments go no operand says. False, and B2 is of no more use, if an operation on up to 16 bytes names a
// vector register, as a copy in memory does for its scratch: that can't be one of the upper 16.
static bool b2n_swap_banks(WfOptB2FuncOut* b2)
{
    bool ok = true;
    for (uint32_t k = 0u; k < b2->pmop_count + b2->edge_mop_count && ok; k += 1u)
    {
        WfOptPhysMop* const m = k < b2->pmop_count ? &b2->pmops[k] : &b2->edge_mops[k - b2->pmop_count];
        uint8_t* const regs[4] = { &m->dst_reg, &m->src0_reg, &m->src1_reg, &m->idx_reg };
        for (uint32_t r = 0u; r < 4u; r += 1u)
        {
            const bool vector = wf_b2_reg_rclass(*regs[r]) == WF_B2_RC_XMM;
            const uint8_t lane = vector ? wf_b2_reg_lane(*regs[r]) : 0u;
            *regs[r] = (lane & 15u) != 0u ? wf_b2_make_reg(WF_B2_RC_XMM, lane ^ 16u) : *regs[r];
            ok = ok && (!vector || m->width > 16u);
        }
    }
    return ok;
}

// Whether FN has an instruction that this processor lacks. All others are in isa.h's set, without which the test itself
// doesn't start.
static bool b2n_lacks_sha(const B2nNative* n, const WfOptFunc* fn)
{
    bool uses = false;
    for (uint32_t i = 0u; i < fn->inst_count && !n->has_sha && !uses; i += 1u)
    {
        const uint32_t what = wf_ir_aux_lo(fn->aux[i].imm_u64) & 0xFFu;
        uses = (fn->insts[i].op == WF_IR_OP_VEC_BIN && what >= WF_VEC_SHA1NEXTE && what <= WF_VEC_SHA256MSG2) || (fn->insts[i].op == WF_IR_OP_X86_SYS && what == WF_X86_SHA256RNDS2);
    }
    return uses;
}

static uint32_t b2n_clang_way(const char* name);

static bool b2n_lacks_avx512(const B2nNative* n, const WfOptFunc* fn)
{
    bool uses = (!n->has_avx512 && (fn->isa & BUSTER_WF_ISA_AVX512F) != 0u) ||
                (!n->has_avx512vbmi && (fn->isa & BUSTER_WF_ISA_AVX512VBMI) != 0u) ||
                (!n->has_avx512vbmi2 && (fn->isa & BUSTER_WF_ISA_AVX512VBMI2) != 0u);
    for (uint32_t i = 0u; i < fn->inst_count && (!n->has_avx512 || !n->has_avx512vbmi) && !uses; i += 1u)
    {
        if (fn->insts[i].op == WF_IR_OP_X86_SYS)
        {
            const uint32_t what = wf_ir_aux_lo(fn->aux[i].imm_u64) & 0xFFu;
            uses = (!n->has_avx512 && (what == WF_X86_VPCMPUB || what == WF_X86_VMOVDQU8 || what == WF_X86_VPERMI2B)) ||
                   (!n->has_avx512vbmi && what == WF_X86_VPERMI2B);
        }
    }
#if !defined(__AVX512F__)
    // Clang requires TU-level -mavx512f (not just target("avx512f")) to pass 64B vectors in zmm0..zmm7.
    if (!uses && fn->sym_id < n->suite.mod.sym_count)
    {
        const uint32_t way = b2n_clang_way(wf_opt_mod_sym_name(&n->suite.mod, fn->sym_id));
        uses = way != UINT32_MAX && way >= B2N_WAY_CLANG + 3u;
    }
#endif
    return uses;
}

// Another op like op AT before it, which the caller changes. The emitter's buffer has room for it: for 24 ops where a return is, and
// for four more in all.
static void b2n_insert(WfOptEmitOut* emit, uint32_t at)
{
    memmove(emit->ops + at + 1u, emit->ops + at, (size_t)(emit->op_count - at) * sizeof(*emit->ops));
    emit->op_count += 1u;
    for (uint32_t k = 0u; k < emit->label_count; k += 1u)
    {
        emit->label_op[k] += emit->label_op[k] > at ? 1u : 0u;
    }
}

static bool b2n_is_vector(const WfOptPhysMop* m, uint32_t vi)
{
    return m->op == wf_vi_op(vi) && (m->cc_scale & BUSTER_WF_VI_CS_LIST) == wf_vi_cs(vi);
}

// Which of vec.un's and vec.bin's operations from FIRST to LAST the encoder's instruction M is, or WF_VEC_COUNT for none.
static uint32_t b2n_vec_of(const WfOptPhysMop* m, uint32_t first, uint32_t last)
{
    uint32_t what = WF_VEC_COUNT;
    for (uint32_t k = first; k <= last; k += 1u)
    {
        what = wf_vi_of_vec[k] != WF_VI_NONE && b2n_is_vector(m, wf_vi_of_vec[k]) ? k : what;
    }
    return what;
}

// Whether the encoder's instruction M is a gather, or with SCATTERS one of those.
static bool b2n_is_gather(const WfOptPhysMop* m, bool scatters)
{
    return b2n_vec_of(m, scatters ? WF_VEC_SCATTERDD : WF_VEC_GATHERDD, scatters ? WF_VEC_SCATTERQQ : WF_VEC_GATHERQQ) != WF_VEC_COUNT;
}

// Whether only registers are put back between op AT and the function's return.
static bool b2n_returns_soon(const WfOptEmitOut* emit, uint32_t at)
{
    uint32_t next = at + 1u;
    while (next < emit->op_count && emit->ops[next].op == WF_MOP2_LOAD && emit->ops[next].dst_reg < BUSTER_WF_B2_XMM_BASE)
    {
        next += 1u;
    }
    return next < emit->op_count && emit->ops[next].op == WF_MACH_LEAVE;
}

// Gives the first operation of B2 that writes over an operand another register for its result or, with NUMBER, an operand that no instruction for it
// writes over, as K-Emit gets it. False if there is none.
static bool b2n_plant_apart(WfOptB2FuncOut* b2, bool number)
{
    bool planted = false;
    for (uint32_t i = 0u; i < b2->pmop_count && !planted; i += 1u)
    {
        WfOptPhysMop* const m = &b2->pmops[i];
        const uint32_t what = wf_ir_vec_what((uint32_t)m->imm32);
        planted = m->op == WF_MOP2_VEC && wf_ir_vec_overwrites(what);
        m->dst_reg = planted && !number ? m->dst_reg ^ 1u : m->dst_reg;
        m->imm32 = planted && number ? (int32_t)wf_ir_vec_pack(what, wf_ir_vec_shapes[what] == WF_VEC_SHAPE_FUSED ? 3u : 2u) : m->imm32;
    }
    return planted;
}

// A store to a wide slot in what B2 makes of a function: operation AT of its blocks' list, or of its edges'.
typedef struct B2nStore B2nStore;
struct B2nStore
{
    uint32_t at;
    bool edge;
};

#define BUSTER_B2N_MARK (1 << 24) // more than a frame has, and a multiple of every width: added to a slot's displacement, it finds the store in K-Emit's code

// Whether M stores a register to a wide slot: a spill, or a parameter that lives there from the start.
static bool b2n_is_wide_store(const WfOptPhysMop* m)
{
    const bool param = m->op == WF_MOP2_PARAM_IN && (m->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    return (m->op == WF_MOP2_SPILL_STORE || param) && m->width > 16u && m->disp >= 0 && m->disp < BUSTER_B2N_MARK;
}

// Whether B2's checker refuses F's function without one of the COUNT operations in PM and PC, a store to a wide slot: something reads
// what it stores. *AT is the first such one.
static bool b2n_store_matters(B2Faults* f, WfOptPhysMop* pm, WfOptPhysCert* pc, uint32_t* count, uint32_t* at)
{
    bool found = false;
    for (uint32_t k = 0u; k < *count && !found; k += 1u)
    {
        const WfOptPhysMop pm0 = pm[k];
        const WfOptPhysCert pc0 = pc[k];
        if (b2n_is_wide_store(&pm0))
        {
            const size_t tail = (size_t)*count - k - 1u;
            memmove(&pm[k], &pm[k + 1u], tail * sizeof(*pm));
            memmove(&pc[k], &pc[k + 1u], tail * sizeof(*pc));
            *count -= 1u;
            found = !b2_fault_accepts(f, WF_B2_K_RA);
            *count += 1u;
            memmove(&pm[k + 1u], &pm[k], tail * sizeof(*pm));
            memmove(&pc[k + 1u], &pc[k], tail * sizeof(*pc));
            pm[k] = pm0;
            pc[k] = pc0;
            *at = k;
        }
    }
    return found;
}

// The first store to a wide slot of S's function FI that must not write only 16 bytes. If it does, the slot keeps what it had above them.
// That is right where it had the same value, and doesn't matter where nothing reads it, as when K-RA saves a register that an
// operation borrows. So the checker has to refuse the code without the store. It also does where only the 16 bytes are read, which is
// why b2n_shows leaves out every function with a value of up to 16 bytes in a vector register.
static bool b2n_find_store(B2xSuite* s, uint32_t fi, B2nStore* store)
{
    WfOptB2FuncOut out;
    B2Faults f;
    memset(&out, 0, sizeof(out));
    memset(&f, 0, sizeof(f));
    f.arena = &s->scratch;
    f.mod = &s->mod;
    f.fn = &s->mod.funcs[fi];
    f.fi = fi;
    f.out = &out;
    const bool ran = wf_b2_soa_run_func(&s->code.work, &s->code.soa.funcs[fi], fi, WF_B2_K_ALL, true, &out);
    bool found = false;
    for (uint32_t r = 0u; ran && r < out.rpo_count && !found; r += 1u)
    {
        const WfOptBlock* const block = &f.fn->blocks[out.rpo_order[r]];
        const uint32_t first = out.bb_pmop_off[out.rpo_order[r]];
        uint32_t at = 0u;
        found = b2n_store_matters(&f, &out.pmops[first], &out.pcerts[first], &out.bb_pmop_cnt[out.rpo_order[r]], &at);
        *store = (B2nStore){ .at = first + at };
        for (uint32_t e = block->succ_off; e < block->succ_off + block->succ_count && !found; e += 1u)
        {
            // Without any move the edges' tables have nothing.
            if (out.edge_mop_count != 0u && out.edge_mop_cnt[e] != 0u)
            {
                found = b2n_store_matters(&f, &out.edge_mops[out.edge_mop_off[e]], &out.edge_certs[out.edge_mop_off[e]], &out.edge_mop_cnt[e], &at);
                *store = (B2nStore){ .at = out.edge_mop_off[e] + at, .edge = true };
            }
        }
    }
    return found;
}

// Marks STORE in B2, which has to be the same code without certificates, for b2n_plant.
static bool b2n_mark_store(WfOptB2FuncOut* b2, B2nStore store)
{
    WfOptPhysMop* const list = store.edge ? b2->edge_mops : b2->pmops;
    const bool same = store.at < (store.edge ? b2->edge_mop_count : b2->pmop_count) && b2n_is_wide_store(&list[store.at]);
    if (same)
    {
        list[store.at].disp += BUSTER_B2N_MARK;
    }
    return same;
}

// Plants PLANT at the first op of EMIT that it fits, or at every return, since the inputs may reach only one. False if there is none.
static bool b2n_plant(const B2nNative* n, const WfOptB2FuncOut* b2, WfOptEmitOut* emit, enum B2nPlant plant)
{
    const bool everywhere = plant == B2N_PLANT_UNCLEARED || plant == B2N_PLANT_CLEARED;
    bool planted = plant == B2N_PLANT_NONE;
    for (uint32_t i = 0u; i < emit->op_count && (!planted || everywhere) && plant != B2N_PLANT_NONE; i += 1u)
    {
        WfOptPhysMop* const m = &emit->ops[i];
        const bool from_frame = m->op == WF_MOP2_LOAD && (m->flags & BUSTER_WF_ENC_F_MEM_TPOFF) == BUSTER_WF_PMOP_F_MEM_FRAME;
        if (plant == B2N_PLANT_OPERATION && m->op == WF_MOP2_ADD_RR && m->flags == 0u)
        {
            m->op = WF_MOP2_SUB_RR;
            planted = true;
        }
        else if (plant == B2N_PLANT_REGISTER && from_frame && m->dst_reg == BUSTER_WF_B2_GPR_RBX && m->disp == -8)
        {
            // The prologue pushes rbx first, so this is where it comes back.
            m->dst_reg = BUSTER_WF_B2_GPR_RCX;
            planted = true;
        }
        else if (plant == B2N_PLANT_UNCLEARED && b2n_is_vector(m, WF_VI_ZEROUPPER) && b2n_returns_soon(emit, i))
        {
            m->op = WF_MOP2_NOP;
            m->cc_scale = 0u;
            planted = true;
        }
        else if (plant == B2N_PLANT_CLEARED && m->op == WF_MACH_LEAVE)
        {
            b2n_insert(emit, i);
            *m = (WfOptPhysMop){ .op = wf_vi_op(WF_VI_ZEROUPPER), .width = 16u, .cc_scale = wf_vi_cs(WF_VI_ZEROUPPER), .dst_reg = BUSTER_WF_B2_REG_NONE,
                                 .src0_reg = BUSTER_WF_B2_REG_NONE, .src1_reg = BUSTER_WF_B2_REG_NONE, .idx_reg = BUSTER_WF_B2_REG_NONE };
            i += 1u; // past the return, which has moved up
            planted = true;
        }
        else if (plant == B2N_PLANT_SLOT && b2n_is_vector(m, WF_VI_STORE_Q) && m->src0_reg == BUSTER_WF_B2_GPR_RSP)
        {
            // B2nFunc.wide_slots says that the slots lie at rsp itself.
            m->disp += (int32_t)b2->wide_bytes;
            planted = m->disp < (int32_t)((uint32_t)b2->wide_slot_count * b2->wide_bytes);
        }
        else if (plant == B2N_PLANT_HALF && b2n_is_vector(m, WF_VI_STORE_Q) && m->disp >= BUSTER_B2N_MARK)
        {
            m->disp -= BUSTER_B2N_MARK;
            m->width = 16u;
            planted = true;
        }
        else if (plant == B2N_PLANT_VECTOR && b2n_vec_of(m, WF_VEC_PADDB, WF_VEC_PADDQ) != WF_VEC_COUNT)
        {
            const uint32_t vi = wf_vi_of_vec[b2n_vec_of(m, WF_VEC_PADDB, WF_VEC_PADDQ) - WF_VEC_PADDB + WF_VEC_PSUBB];
            m->op = wf_vi_op(vi);
            m->cc_scale = wf_vi_cs(vi);
            planted = true;
        }
        else if (plant == B2N_PLANT_LOWER && (b2n_is_vector(m, WF_VI_GET_16) || b2n_is_vector(m, WF_VI_GET_32) || b2n_is_vector(m, WF_VI_PUT_16) || b2n_is_vector(m, WF_VI_PUT_32)) && m->disp == 1)
        {
            m->disp = 0;
            planted = true;
        }
        else if (plant == B2N_PLANT_FORM)
        {
            for (uint32_t vi = WF_VI_MADD213_PS; vi <= WF_VI_PERM2I_Q && !planted; vi += 1u)
            {
                const uint32_t apart = vi <= WF_VI_NMSUB231_PD ? WF_VI_MADD231_PS - WF_VI_MADD213_PS : WF_VI_PERM2I_B - WF_VI_PERM2T_B;
                const uint32_t start = vi <= WF_VI_NMSUB231_PD ? (uint32_t)WF_VI_MADD213_PS : (uint32_t)WF_VI_PERM2T_B;
                const bool there = vi <= WF_VI_NMSUB231_PD || vi >= WF_VI_PERM2T_B;
                const uint32_t other = vi - start < apart ? vi + apart : vi - apart;
                planted = there && b2n_is_vector(m, vi);
                m->op = planted ? wf_vi_op(other) : m->op;
                m->cc_scale = planted ? (uint8_t)((m->cc_scale & ~BUSTER_WF_VI_CS_LIST) | wf_vi_cs(other)) : m->cc_scale;
            }
        }
        else if (plant == B2N_PLANT_SIGN && b2n_vec_of(m, WF_VEC_CVTI32F32, WF_VEC_CVTF64U64) != WF_VEC_COUNT)
        {
            const uint32_t other = wf_vi_of_vec[((b2n_vec_of(m, WF_VEC_CVTI32F32, WF_VEC_CVTF64U64) - WF_VEC_CVTI32F32) ^ 1u) + WF_VEC_CVTI32F32];
            m->op = wf_vi_op(other);
            m->cc_scale = (uint8_t)((m->cc_scale & ~BUSTER_WF_VI_CS_LIST) | wf_vi_cs(other));
            planted = true;
        }
        else if (plant == B2N_PLANT_THIRD && b2n_vec_of(m, WF_VEC_PAND, WF_VEC_PSRAQI) != WF_VEC_COUNT && m->dst_reg != m->src0_reg)
        {
            m->dst_reg = m->src0_reg;
            planted = true;
        }
        else if (plant == B2N_PLANT_CONSTANT && b2n_is_vector(m, WF_VI_LOAD_Q) && m->width > 16u && (uint32_t)m->imm32 == BUSTER_WF_EMIT_SYM_CONSTS)
        {
            m->width /= 2u;
            planted = true;
        }
        else if (plant == B2N_PLANT_ZEROS && i + 1u < emit->op_count && b2n_is_vector(m, WF_VI_XOR_D) && b2n_is_gather(&m[1], false))
        {
            m->op = WF_MOP2_NOP;
            m->cc_scale = 0u;
            planted = true;
        }
        else if (plant == B2N_PLANT_LANES && m->op >= BUSTER_WF_VI_OP && m->dst_reg == BUSTER_WF_B2_KMASK_IN)
        {
            *m = (WfOptPhysMop){ .op = WF_MOP2_NOP, .dst_reg = BUSTER_WF_B2_REG_NONE, .src0_reg = BUSTER_WF_B2_REG_NONE, .src1_reg = BUSTER_WF_B2_REG_NONE, .idx_reg = BUSTER_WF_B2_REG_NONE };
            planted = true;
        }
        else if (plant == B2N_PLANT_SCALE && (b2n_is_gather(m, false) || b2n_is_gather(m, true)))
        {
            m->cc_scale ^= 1u << 4;
            planted = true;
        }
        else if ((plant == B2N_PLANT_MASK || plant == B2N_PLANT_UNMASKED) && m->op >= BUSTER_WF_VI_OP && (m->cc_scale & BUSTER_WF_VI_CS_MASK) != 0u && !b2n_is_gather(m, false) && !b2n_is_gather(m, true))
        {
            const uint8_t mask = m->cc_scale & BUSTER_WF_VI_CS_MASK;
            m->cc_scale = (uint8_t)((m->cc_scale & ~BUSTER_WF_VI_CS_MASK) | (plant == B2N_PLANT_MASK ? mask % 6u + 1u : 0u));
            planted = true;
        }
        else if (plant == B2N_PLANT_TEST && b2n_is_vector(m, WF_VI_K_TEST) && m->src0_reg != m->src1_reg && (m[1].op == WF_MOP2_JCC || m[1].op == WF_MOP2_SETCC) &&
                 (m[1].cc_scale & 15u) == wf_b2_mask_cc(WF_VEC_KALL))
        {
            const uint8_t first = m->src0_reg;
            m->src0_reg = m->src1_reg;
            m->src1_reg = first;
            planted = true;
        }
        else if (plant == B2N_PLANT_ORDER && b2n_vec_of(m, WF_VEC_CMPI8, WF_VEC_CMPF64) != WF_VEC_COUNT)
        {
            m->disp ^= 1;
            planted = true;
        }
        else if ((plant == B2N_PLANT_BESIDE || plant == B2N_PLANT_PAGE) && b2n_store_to_global(m))
        {
            const uint64_t from = n->suite.fresh.sym_addr[m->imm32];
            uint32_t past = 0u;
            for (uint32_t k = 0u; k < n->suite.globals; k += 1u)
            {
                const WfInterpObj* const o = &n->suite.fresh.objs[k];
                past = o->base == from ? (plant == B2N_PLANT_BESIDE ? o->size : o->mapped_bytes) : past;
            }
            b2n_insert(emit, i);
            m->disp = (int32_t)past;
            planted = true;
        }
    }
    return planted;
}

static bool b2n_returns_signed(const WfOptFunc* fn)
{
    bool is_signed = false;
    for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
    {
        is_signed = is_signed || (fn->insts[i].op == WF_IR_OP_RET && (fn->aux[i].meta & BUSTER_WF_IR_RET_SIGNED) != 0u);
    }
    return is_signed;
}

// Whether function FI, whose operations are B2, writes to an upper half of one of xmm0 to xmm15: in one of its operations or edges,
// or by the calling convention, with a parameter or a call's result of more than 16 bytes in a register. A parameter in memory that
// goes to a spill slot does as well on a target without xmm16.
static bool b2n_dirties(const B2nNative* n, uint32_t fi, const WfOptB2FuncOut* b2)
{
    const WfOptFunc* const fn = &n->suite.mod.funcs[fi];
    const uint64_t with_upper = BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512BW | BUSTER_WF_ISA_AVX512CD | BUSTER_WF_ISA_AVX512DQ | BUSTER_WF_ISA_AVX512VL;
    bool dirties = false;
    for (uint32_t k = 0u; k < b2->pmop_count + b2->edge_mop_count; k += 1u)
    {
        const WfOptPhysMop* const m = k < b2->pmop_count ? &b2->pmops[k] : &b2->edge_mops[k - b2->pmop_count];
        const uint32_t to = m->op == WF_MOP2_ARG_MOV ? m->cc_scale & 31u : m->dst_reg;
        dirties = dirties || (m->width > 16u && to >= BUSTER_WF_B2_XMM_BASE && to < BUSTER_WF_B2_KMASK_BASE);
        dirties = dirties || (m->op == WF_MOP2_RESULT && (m->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u &&
                              (m->flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u &&
                              (m->cc_scale == WF_IR_ABI_VEC32 || m->cc_scale == WF_IR_ABI_VEC64));
        dirties = dirties || (m->op == WF_MOP2_RESULT && m->width > 16u && m->dst_reg == BUSTER_WF_B2_REG_NONE);
        dirties = dirties || (m->width > 16u && (m->op == WF_MOP2_CALL_REL || m->op == WF_MOP2_CALL_IND)); // its result, used or not
        dirties = dirties || (m->op == WF_MOP2_PARAM_IN && m->width > 16u && (m->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u && (fn->isa & with_upper) != with_upper);
    }
    for (uint32_t k = 0u; k < fn->param_count; k += 1u)
    {
        const WfB2iSpot* const s = &n->suite.pair.machine.spots[fn->param_off + k];
        dirties = dirties || (s->in_regs && wf_ir_abi_part_bytes(s->cls) > 16u);
    }
    return dirties;
}

// Whether function FI, whose operations are B2, has a wide value in one of xmm0 to xmm15 only where all of xmm16 to xmm31 have a use
// as well, if its target has those. No run shows that either: such a function is right, but it needs a vzeroupper. One that passes,
// takes or returns such a value has it in the lower registers anyway, and a scalar's register that is borrowed is saved whole.
static bool b2n_fills_upper_first(const B2nNative* n, uint32_t fi, const WfOptB2FuncOut* b2)
{
    uint64_t used = 0u;
    uint64_t holds = 0u; // by an operation that is no save
    bool passes = (wf_ir_type_isa(WF_IR_TY_V512) & ~n->suite.mod.funcs[fi].isa) != 0u;
    for (uint32_t k = 0u; k < b2->pmop_count + b2->edge_mop_count; k += 1u)
    {
        const WfOptPhysMop* const m = k < b2->pmop_count ? &b2->pmops[k] : &b2->edge_mops[k - b2->pmop_count];
        const uint8_t regs[4] = { m->dst_reg, m->src0_reg, m->src1_reg, m->idx_reg };
        const bool saves = m->op == WF_MOP2_SPILL_STORE || m->op == WF_MOP2_RELOAD_LOAD;
        const bool moves = m->op == WF_MOP2_LOAD || m->op == WF_MOP2_STORE || m->op == WF_MOP2_MOV_RR || m->op == WF_MOP2_CMOVCC;
        passes = passes || (m->width > 16u && !saves && !moves);
        for (uint32_t r = 0u; r < 4u && m->width > 16u; r += 1u)
        {
            const uint64_t reg = regs[r] < BUSTER_WF_B2_PHYS_REG_COUNT ? UINT64_C(1) << regs[r] : 0u;
            used |= reg;
            holds |= saves ? 0u : reg;
        }
    }
    return passes || ((holds >> BUSTER_WF_B2_XMM_BASE) & 0xFFFFu) == 0u || (used >> BUSTER_WF_B2_XMM_HIGH_BASE) == 0xFFFFu;
}

// What is wrong with the upper halves of xmm0 to xmm15 at a call or a return of function F that has nothing there itself, in a run of
// function RUNNING: KEPT, all are as they were before the run, or CLEAR, or each is one of the two, EITHER. NULL if nothing is.
static const char* b2n_judge_uppers(const B2nFunc* f, const B2nFunc* running, bool kept, bool clear, bool either)
{
    const bool may_clear = running->may_clear || running->narrows;
    return f->dirties                                      ? (clear ? NULL : "without a vzeroupper in a function that writes to an upper half")
           : f->zeroes || (clear && !may_clear)            ? "with a vzeroupper that nothing needs"
           : kept || clear || (either && running->narrows) ? NULL
                                                           : "with something in an upper half that no vzeroupper follows";
}

// The function whose code for TARGET has offset AT of the block.
static const B2nFunc* b2n_func_at(const B2nNative* n, uint32_t target, uint32_t at)
{
    const B2nFunc* f = &n->funcs[target][n->running];
    if (at < f->at || at - f->at >= f->bytes)
    {
        uint32_t lo = 0u;
        for (uint32_t hi = n->placed; hi - lo > 1u;)
        {
            const uint32_t mid = lo + (hi - lo) / 2u;
            const B2nFunc* const at_mid = &n->funcs[n->by_place[mid] / n->suite.mod.func_count][n->by_place[mid] % n->suite.mod.func_count];
            lo = at_mid->at <= at ? mid : lo;
            hi = at_mid->at <= at ? hi : mid;
        }
        f = &n->funcs[n->by_place[lo] / n->suite.mod.func_count][n->by_place[lo] % n->suite.mod.func_count];
    }
    return f;
}

static void b2n_note_call(void)
{
    B2nNative* const n = b2n_running;
    const uint32_t target = n->shared->target;
    const B2nFunc* const f = b2n_func_at(n, target, (uint32_t)(b2n_back - (uint64_t)(uintptr_t)n->block) - 1u); // in the call, which may be the last
    if (!n->has_avx512)
    {
        uint32_t kept = 0xFu;
        uint32_t clear = 0xFu;
        uint32_t either = 0xFu;
        for (uint32_t r = 0u; r < 16u; r += 1u)
        {
            uint64_t q2 = 0u;
            uint64_t q3 = 0u;
            memcpy(&q2, b2n_saved_ymm[r] + 16u, 8u);
            memcpy(&q3, b2n_saved_ymm[r] + 24u, 8u);
            const uint32_t same = (q2 == b2n_upper_q ? 4u : 0u) | (q3 == b2n_upper_q ? 8u : 0u) | 3u;
            const uint32_t zero = (q2 == 0u ? 4u : 0u) | (q3 == 0u ? 8u : 0u) | 3u;
            kept &= same;
            clear &= zero;
            either &= same | zero;
        }
        b2n_upper_masks[0] = (uint8_t)(kept | 0xF0u);
        b2n_upper_masks[1] = (uint8_t)(clear | 0xF0u);
        b2n_upper_masks[2] = (uint8_t)(either | 0xF0u);
    }
    const char* const wrong = b2n_judge_uppers(f, &n->funcs[target][n->running], (b2n_upper_masks[0] | 3u) == 0xFFu, (b2n_upper_masks[1] | 3u) == 0xFFu, (b2n_upper_masks[2] | 3u) == 0xFFu);
    n->uppers_wrong = n->uppers_wrong == NULL ? wrong : n->uppers_wrong;
}

// Whether the wide spill slots of B2 lie at multiples of their size in EMIT, which no run shows, since every move takes any address:
// rsp is rounded down to one, and what is at rsp has a multiple of its own size for its displacement. An alloca moves rsp, and
// there the slots are where they are.
static bool b2n_slots_aligned(const WfOptB2FuncOut* b2, const WfOptEmitOut* emit)
{
    uint32_t rounded = 16u;
    bool moves = false;
    bool ok = true;
    for (uint32_t i = 0u; i < b2->pmop_count; i += 1u)
    {
        moves = moves || b2->pmops[i].op == WF_MOP2_ALL_DYN;
    }
    for (uint32_t i = 0u; i < emit->op_count; i += 1u)
    {
        const WfOptPhysMop* const m = &emit->ops[i];
        const bool wide = m->width > 16u && (b2n_is_vector(m, WF_VI_LOAD_Q) || b2n_is_vector(m, WF_VI_STORE_Q));
        rounded = m->op == WF_MOP2_AND_RI && m->dst_reg == BUSTER_WF_B2_GPR_RSP ? (uint32_t)-m->disp : rounded;
        ok = ok && (!wide || m->src0_reg != BUSTER_WF_B2_GPR_RSP || (uint32_t)m->disp % m->width == 0u);
    }
    return b2->wide_slot_count == 0u || moves || (ok && rounded % b2->wide_bytes == 0u);
}

// Function FI for TARGET through B2, K-Emit and the encoder to the block's end, with PLANT in it, and its relocations to the
// list. Returns why it has no code, or NULL.
// Whether function NAME, if it is goto_loop or goto_frame, jumps to its address at the end of both ways to it, from the same register
// or slot, and nowhere jumps to such a jump (#6534). goto_frame's address is in a slot.
static bool b2n_check_gotos(B2nNative* n, const char* name, const WfOptEmitOut* emit)
{
    const bool framed = strcmp(name, "goto_frame") == 0;
    const bool looks = framed || strcmp(name, "goto_loop") == 0;
    const WfOptPhysMop* first = NULL;
    uint32_t jumps = 0u;
    bool ok = true;
    for (uint32_t i = 0u; i < emit->op_count && looks; i += 1u)
    {
        const WfOptPhysMop* const m = &emit->ops[i];
        const uint32_t to = m->op == WF_MOP2_JMP ? emit->label_op[m->disp] : emit->op_count;
        ok = ok && (to >= emit->op_count || emit->ops[to].op != WF_MOP2_JMP_IND);
        if (m->op == WF_MOP2_JMP_IND)
        {
            first = first == NULL ? m : first;
            ok = ok && memcmp(first, m, sizeof(*m)) == 0 && ((m->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u) == framed;
            jumps += 1u;
        }
    }
    ok = !looks || (ok && jumps == 2u);
    n->gotos += looks && ok ? 1u : 0u;
    if (!ok)
    {
        fprintf(stderr, "[exec] FAIL: %s has %u indirect jumps, or a jump to one\n", name, jumps);
    }
    return ok;
}

static const char* b2n_compile(B2nNative* n, uint32_t target, uint32_t fi, enum B2nPlant plant)
{
    static const uint32_t isas[B2N_TARGETS] = { [B2N_TARGET_FULL] = BUSTER_WF_B2_ISA_ALL, [B2N_TARGET_SWAPPED] = BUSTER_WF_B2_ISA_ALL };
    B2xSuite* const s = &n->suite;
    WfOptB2Work* const work = &s->code.work;
    B2nFunc* const f = &n->funcs[target][fi];
    WfOptB2FuncOut b2;
    WfOptEmitOut emit;
    const char* why = NULL;
    const bool swapped = target == B2N_TARGET_SWAPPED;
    const bool half = plant == B2N_PLANT_HALF;
    B2nStore store = { 0 };
    memset(&b2, 0, sizeof(b2));
    memset(&emit, 0, sizeof(emit));
    memset(f, 0, sizeof(*f));
    n->text_used = (n->text_used + 15u) & ~15u;
    work->isa = isas[target];
    // To the compiler this one is from outside.
    WfOptSymbol* const outside = &s->mod.syms[n->thread_syms[1]];
    const uint8_t kind = outside->kind;
    outside->kind = WF_IR_SYM_GLOBAL_EXTERN;
    if (b2n_lacks_sha(n, &s->mod.funcs[fi]))
    {
        why = BUSTER_B2N_NO_SHA;
    }
    else if (half && !b2n_find_store(s, fi, &store))
    {
        why = "there is no place for the mistake";
    }
    // Without certificates, as the compiler runs it.
    else if (!wf_b2_soa_run_func(work, &s->code.soa.funcs[fi], fi, WF_B2_K_ALL, false, &b2))
    {
        why = "B2 gives up on it";
    }
    else if (swapped && !b2n_swap_banks(&b2))
    {
        f->first = true;
        f->same = true;
    }
    else if ((plant == B2N_PLANT_APART || plant == B2N_PLANT_NUMBER) && !b2n_plant_apart(&b2, plant == B2N_PLANT_NUMBER))
    {
        why = "there is no place for the mistake";
    }
    else if (half && !b2n_mark_store(&b2, store))
    {
        why = "another store than with certificates";
    }
    else if (!wf_opt_emit_func(&work->arena, &s->mod, &s->mod.funcs[fi], &b2, work->isa, true, &emit))
    {
        why = emit.refused;
    }
    else if (!b2n_slots_aligned(&b2, &emit))
    {
        why = "a wide spill slot that isn't aligned";
    }
    else if (!b2n_check_gotos(n, wf_opt_mod_sym_name(&s->mod, s->mod.funcs[fi].sym_id), &emit))
    {
        why = "a jump to an indirect jump";
    }
    else if (!swapped && !b2n_fills_upper_first(n, fi, &b2))
    {
        why = "a wide value in xmm0 to xmm15 where one of xmm16 to xmm31 is free";
    }
    else if (!b2n_plant(n, &b2, &emit, plant))
    {
        why = "there is no place for the mistake";
    }
    else
    {
        const uint32_t const_bytes = emit.const_count * 16u;
        WfOptEncReloc* const relocs = (WfOptEncReloc*)wf_opt_ir_arena_alloc(&work->arena, ((size_t)emit.op_count + 1u) * sizeof(WfOptEncReloc), 64u);
        uint32_t* const label_off = (uint32_t*)wf_opt_ir_arena_alloc(&work->arena, ((size_t)emit.label_count + 1u) * sizeof(uint32_t), 64u);
        const WfOptEncJob job = {
            .ops = emit.ops,
            .op_count = emit.op_count,
            .label_count = emit.label_count,
            .label_op = emit.label_op,
            .label_off = label_off,
            .out = n->block + n->text_used,
            .out_cap = BUSTER_B2N_TEXT_CAP - n->text_used,
            .text_base = n->text_used,
            .relocs = relocs,
            .reloc_cap = emit.op_count + 1u,
            // Encoded against the function's own target ISA (mirroring work->isa for BMI1/BMI2 since TARGET_FULL tests
            // BMI on baseline functions too); AVX-512 functions are still checked and encoded on v3 hosts, then skipped
            // before execution if this processor lacks AVX-512.
            .isa = (s->mod.funcs[fi].isa & ~(BUSTER_WF_ISA_BMI | BUSTER_WF_ISA_BMI2)) |
                   ((work->isa & BUSTER_WF_B2_ISA_BMI1) != 0u ? BUSTER_WF_ISA_BMI : 0u) |
                   ((work->isa & BUSTER_WF_B2_ISA_BMI2) != 0u ? BUSTER_WF_ISA_BMI2 : 0u),
        };
        const bool room = relocs != NULL && label_off != NULL && n->consts_used + const_bytes <= BUSTER_B2N_CONST_CAP;
        const WfOptEncResult r = room ? wf_opt_enc_job(&job, &n->enc) : (WfOptEncResult){ .status = WF_ENC_ERR_OUT_CAP };
        if (r.status != WF_ENC_OK || n->reloc_count + r.reloc_count > BUSTER_B2N_RELOC_CAP)
        {
            why = r.status == WF_ENC_ERR_OP ? "an op has no encoding" : "the block is full";
        }
        else if (b2n_lacks_avx512(n, &s->mod.funcs[fi]))
        {
            why = BUSTER_B2N_NO_AVX512;
        }
        else
        {
            wf_opt_emit_tables(&emit, label_off, n->block + n->text_used);
            memcpy(n->block + BUSTER_B2N_CONSTS_AT + n->consts_used, emit.consts, const_bytes);
            f->at = n->text_used;
            f->bytes = r.bytes;
            f->code = r.bytes;
            for (uint32_t k = 0u; k < emit.table_count; k += 1u)
            {
                f->code = label_off[emit.tables[k].label] < f->code ? label_off[emit.tables[k].label] : f->code;
            }
            f->consts_at = BUSTER_B2N_CONSTS_AT + n->consts_used;
            f->is_signed = b2n_returns_signed(&s->mod.funcs[fi]);
            f->dirties = b2n_dirties(n, fi, &b2);
            for (uint32_t k = 0u; k < emit.op_count; k += 1u)
            {
                const WfOptPhysMop* const m = &emit.ops[k];
                f->zeroes = f->zeroes || b2n_is_vector(m, WF_VI_ZEROUPPER);
                f->narrows = f->narrows || (m->op >= BUSTER_WF_VI_OP && m->dst_reg >= BUSTER_WF_B2_XMM_BASE && m->dst_reg < BUSTER_WF_B2_KMASK_BASE);
            }
            f->wide_slots = b2.wide_slot_count;
            for (uint32_t k = 0u; k < b2.pmop_count; k += 1u)
            {
                const uint8_t op = b2.pmops[k].op;
                f->wide_slots = op == WF_MOP2_STK_ARG || op == WF_MOP2_ALL_DYN || op == WF_MOP2_WIDE || op == WF_MOP2_COPY || op == WF_MOP2_MEMCPY ? 0u : f->wide_slots;
            }
            for (uint32_t k = 0u; k < r.reloc_count; k += 1u)
            {
                n->relocs[n->reloc_count] = (B2nReloc){
                    .target = target, .func = fi, .at = relocs[k].offset, .sym = relocs[k].sym_idx, .addend = relocs[k].addend, .type = relocs[k].type,
                };
                n->reloc_count += 1u;
            }
            n->text_used += r.bytes;
            n->consts_used += const_bytes;
        }
    }
    outside->kind = kind;
    f->refused = why;
    return why;
}

// The function of the module that relocation R names, or UINT32_MAX.
static uint32_t b2n_callee(const B2nNative* n, const B2nReloc* r)
{
    const WfOptModule* const mod = &n->suite.mod;
    return r->sym < mod->sym_count && mod->syms[r->sym].kind == WF_IR_SYM_FUNC_DEF ? mod->syms[r->sym].func_idx : UINT32_MAX;
}

// Which of the two thread-local objects symbol SYM is.
static uint32_t b2n_thread_of(const B2nNative* n, uint32_t sym)
{
    return sym == n->thread_syms[1] ? 1u : 0u;
}

// The way out to the function of clang's that NAME is IR for, or UINT32_MAX.
static uint32_t b2n_clang_way(const char* name)
{
    uint32_t way = UINT32_MAX;
    for (uint32_t k = 0u; k < B2N_WAYS - B2N_WAY_CLANG && name[0] == 'c'; k += 1u)
    {
        way = strcmp(name, b2n_clang_names[k]) == 0 ? B2N_WAY_CLANG + k : way;
    }
    return way;
}

// Where relocation R's symbol is, in the block, or 0.
static uint64_t b2n_address(const B2nNative* n, const B2nReloc* r)
{
    const WfOptModule* const mod = &n->suite.mod;
    const uint32_t callee = b2n_callee(n, r);
    uint64_t at = 0u;
    if (r->sym == BUSTER_WF_EMIT_SYM_CONSTS)
    {
        at = (uint64_t)(uintptr_t)n->block + n->funcs[r->target][r->func].consts_at;
    }
    else if (r->sym >= BUSTER_WF_EMIT_SYM_HELPER)
    {
        at = (uint64_t)(uintptr_t)n->block + (r->sym - BUSTER_WF_EMIT_SYM_HELPER) * BUSTER_B2N_WAY_BYTES;
    }
    else if ((r->sym & BUSTER_WF_EMIT_SYM_GOTTPOFF) != 0u)
    {
        // The distances are the first of the constants.
        at = (uint64_t)(uintptr_t)n->block + BUSTER_B2N_CONSTS_AT + 8u * b2n_thread_of(n, r->sym & ~BUSTER_WF_EMIT_SYM_GOTTPOFF);
    }
    else if (callee != UINT32_MAX)
    {
        const uint32_t way = b2n_clang_way(wf_opt_mod_sym_name(mod, r->sym));
        at = (uint64_t)(uintptr_t)n->block + (way != UINT32_MAX ? way * BUSTER_B2N_WAY_BYTES : b2n_code(n, r->target, callee)->at);
    }
    else if (r->sym < mod->sym_count && mod->syms[r->sym].kind == WF_IR_SYM_FUNC_EXTERN)
    {
        const char* const name = wf_opt_mod_sym_name(mod, r->sym);
        const uint32_t way = strcmp(name, "printf") == 0 ? B2N_WAY_PRINTF : strcmp(name, "strlen") == 0 ? B2N_WAY_STRLEN : B2N_WAYS;
        at = way < B2N_WAYS ? (uint64_t)(uintptr_t)n->block + way * BUSTER_B2N_WAY_BYTES : 0u;
    }
    else if (r->sym < mod->sym_count)
    {
        at = n->suite.fresh.sym_addr[r->sym];
    }
    return at;
}

// Resolves the relocations from FIRST on. False when one leads nowhere.
static bool b2n_link(B2nNative* n, uint32_t first)
{
    bool ok = true;
    for (uint32_t k = first; k < n->reloc_count; k += 1u)
    {
        const B2nReloc* const r = &n->relocs[k];
        if (n->funcs[r->target][r->func].refused == NULL)
        {
            const uint64_t to = b2n_address(n, r);
            const bool in_thread = r->type == BUSTER_WF_ENC_RELOC_TPOFF32;
            const int64_t distance = in_thread ? b2n_thread_offset(b2n_thread_of(n, r->sym)) + r->addend
                                               : (int64_t)(to + (uint64_t)(int64_t)r->addend - ((uint64_t)(uintptr_t)n->block + r->at));
            const int32_t field = (int32_t)distance;
            ok = ok && to != 0u && field == distance;
            memcpy(n->block + r->at, &field, sizeof(field));
        }
    }
    return ok;
}

static bool b2n_protect(B2nNative* n, bool write)
{
    return mprotect(n->block, BUSTER_B2N_TEXT_CAP, write ? PROT_READ | PROT_WRITE : PROT_READ | PROT_EXEC) == 0;
}

// Puts the globals' bytes back as they are before anything runs.
static void b2n_ready(B2nNative* n)
{
    for (uint32_t i = 0u; i < n->suite.globals; i += 1u)
    {
        const WfInterpObj* const o = &n->suite.fresh.objs[i];
        if (o->readonly == 0u)
        {
            memcpy((void*)(uintptr_t)o->page_base, o->data, o->mapped_bytes);
        }
    }
}

// The block, the globals of MADE's module, and every function's code.
static bool b2n_open(B2nNative* n, const B2xSuite* made)
{
    uint32_t eax = 0u;
    uint32_t ebx = 0u;
    uint32_t ecx = 0u;
    uint32_t edx = 0u;
    memset(n, 0, sizeof(*n));
    n->suite = *made;
    n->has_sha = __get_cpuid_count(7u, 0u, &eax, &ebx, &ecx, &edx) != 0 && (ebx & bit_SHA) != 0u;
    n->has_avx512 = __builtin_cpu_supports("x86-64-v4") != 0;
    n->has_avx512vbmi = n->has_avx512 && __builtin_cpu_supports("avx512vbmi") != 0;
    n->has_avx512vbmi2 = n->has_avx512 && __builtin_cpu_supports("avx512vbmi2") != 0;
    void* const block = mmap(NULL, BUSTER_B2N_BLOCK, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    void* const shared = mmap(NULL, sizeof(B2nShared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    n->block = block != MAP_FAILED ? (uint8_t*)block : NULL;
    n->shared = shared != MAP_FAILED ? (B2nShared*)shared : NULL;
    bool ok = n->block != NULL && n->shared != NULL && b2n_protect(n, true) &&
              mprotect(n->block + BUSTER_B2N_CONSTS_AT, BUSTER_B2N_CONST_CAP, PROT_READ | PROT_WRITE) == 0 &&
              mprotect(n->block + BUSTER_B2N_STACK_AT, BUSTER_B2N_STACK_CAP, PROT_READ | PROT_WRITE) == 0;
    ok = ok && b2x_suite_ready(&n->suite, (uint64_t)(uintptr_t)n->block + BUSTER_B2N_GLOBALS_AT);
    n->relocs = (B2nReloc*)malloc((size_t)BUSTER_B2N_RELOC_CAP * sizeof(B2nReloc));
    for (uint32_t t = 0u; t < B2N_TARGETS; t += 1u)
    {
        n->funcs[t] = (B2nFunc*)calloc((size_t)n->suite.mod.func_count + 1u, sizeof(B2nFunc));
        ok = ok && n->funcs[t] != NULL;
    }
    ok = ok && n->relocs != NULL && wf_opt_ir_arena_init(&n->enc_arena, (size_t)BUSTER_B2N_OP_CAP * 72u + ((size_t)1u << 20)) &&
         wf_opt_enc_work_init(&n->enc, &n->enc_arena, BUSTER_B2N_OP_CAP);
    n->by_place = (uint32_t*)malloc(((size_t)n->suite.mod.func_count + 1u) * B2N_TARGETS * sizeof(uint32_t));
    n->beside = (uint8_t*)calloc((size_t)n->suite.mod.func_count + 1u, 1u);
    ok = ok && n->by_place != NULL && n->beside != NULL;
    for (uint32_t c = 0u; c < n->suite.gen.count && ok; c += 1u)
    {
        n->beside[n->suite.mod.syms[n->suite.gen.cases[c].sym].func_idx] = n->suite.gen.cases[c].beside != 0u ? 1u : 0u;
    }
    for (uint32_t i = 0u; i < n->suite.globals && ok; i += 1u)
    {
        WfInterpObj* const o = &n->suite.fresh.objs[i];
        void* const at = (void*)(uintptr_t)o->page_base;
        ok = o->page_base + o->mapped_bytes < (uint64_t)(uintptr_t)n->block + BUSTER_B2N_BLOCK && mprotect(at, o->mapped_bytes, PROT_READ | PROT_WRITE) == 0;
        if (ok)
        {
            memcpy(at, o->data, o->mapped_bytes);
            ok = o->readonly == 0u || mprotect(at, o->mapped_bytes, PROT_READ) == 0;
        }
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            const uint32_t sym = b2x_symbol(&n->suite, b2n_thread_names[k]);
            const bool its = sym < n->suite.mod.sym_count && n->suite.fresh.sym_addr[sym] == o->base;
            n->thread_syms[k] = its ? sym : n->thread_syms[k];
            n->thread_objs[k] = its && o->size == BUSTER_B2N_THREAD_BYTES ? o : n->thread_objs[k];
        }
    }
    ok = ok && n->thread_objs[0] != NULL && n->thread_objs[1] != NULL;
    if (ok)
    {
        const int64_t offsets[2] = { b2n_thread_offset(0u), b2n_thread_offset(1u) };
        memcpy(n->block + BUSTER_B2N_CONSTS_AT, offsets, sizeof(offsets));
        n->consts_used = sizeof(offsets);
        const uint64_t out_narrow = (uint64_t)(uintptr_t)(void*)(n->has_avx512 ? b2n_outside : b2n_outside_v3);
        const uint64_t out_wide = (uint64_t)(uintptr_t)(void*)(n->has_avx512 ? b2n_outside_wide : b2n_outside_wide_v3);
        for (uint32_t k = 0u; k < B2N_WAYS; k += 1u)
        {
            // movabs r11, the function; movabs r10, b2n_outside or b2n_outside_wide; jmp r10
            uint8_t* const at = n->block + k * BUSTER_B2N_WAY_BYTES;
            const uint64_t to = b2n_way(k);
            const uint64_t through = k < B2N_WAY_CLANG ? out_narrow : out_wide;
            const uint8_t bytes[23] = { [0] = 0x49u, [1] = 0xBBu, [10] = 0x49u, [11] = 0xBAu, [20] = 0x41u, [21] = 0xFFu, [22] = 0xE2u };
            memcpy(at, bytes, sizeof(bytes));
            memcpy(at + 2u, &to, 8u);
            memcpy(at + 12u, &through, 8u);
        }
        n->text_used = B2N_WAYS * BUSTER_B2N_WAY_BYTES;
        for (uint32_t fi = 0u; fi < n->suite.mod.func_count; fi += 1u)
        {
            const WfOptFunc* const fn = &n->suite.mod.funcs[fi];
            const B2nFunc* const first = &n->funcs[B2N_TARGET_FULL][fi];
            const bool swaps = (wf_ir_type_isa(WF_IR_TY_V512) & ~fn->isa) == 0u && b2n_only_wide(fn);
            for (uint32_t t = 0u; t < B2N_TARGETS; t += 1u)
            {
                B2nFunc* const f = &n->funcs[t][fi];
                f->first = t == B2N_TARGET_SWAPPED && !swaps;
                f->same = f->first;
                if (!f->first)
                {
                    (void)b2n_compile(n, t, fi, B2N_PLANT_NONE);
                }
                if (!f->first)
                {
                    n->by_place[n->placed] = t * n->suite.mod.func_count + fi;
                    n->placed += f->refused == NULL ? 1u : 0u;
                    f->same = f != first && f->bytes == first->bytes && memcmp(n->block + f->at, n->block + first->at, f->bytes) == 0;
                }
            }
        }
        // A function that names one without code has none either.
        for (bool changed = true; changed;)
        {
            changed = false;
            for (uint32_t k = 0u; k < n->reloc_count; k += 1u)
            {
                const uint32_t callee = b2n_callee(n, &n->relocs[k]);
                B2nFunc* const f = &n->funcs[n->relocs[k].target][n->relocs[k].func];
                const char* const callee_refused = callee != UINT32_MAX ? b2n_code(n, n->relocs[k].target, callee)->refused : NULL;
                if (callee_refused != NULL && f->refused == NULL)
                {
                    f->refused = strcmp(callee_refused, BUSTER_B2N_NO_AVX512) == 0 ? BUSTER_B2N_NO_AVX512 : "a call to one of the others";
                    changed = true;
                }
            }
        }
        // Nor is an upper half that something else may clear in a function's hands. A call through a pointer may be to any.
        for (uint32_t k = 0u; k < n->placed; k += 1u)
        {
            const uint32_t fi = n->by_place[k] % n->suite.mod.func_count;
            const WfOptFunc* const fn = &n->suite.mod.funcs[fi];
            B2nFunc* const f = &n->funcs[n->by_place[k] / n->suite.mod.func_count][fi];
            f->may_clear = f->dirties;
            for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
            {
                f->may_clear = f->may_clear || fn->insts[i].op == WF_IR_OP_CALL_IND;
                f->narrows = f->narrows || fn->insts[i].op == WF_IR_OP_CALL_IND;
            }
        }
        for (bool changed = true; changed;)
        {
            changed = false;
            for (uint32_t k = 0u; k < n->reloc_count; k += 1u)
            {
                const uint32_t callee = b2n_callee(n, &n->relocs[k]);
                B2nFunc* const f = &n->funcs[n->relocs[k].target][n->relocs[k].func];
                const B2nFunc* const called = callee != UINT32_MAX ? b2n_code(n, n->relocs[k].target, callee) : f;
                changed = changed || (called->may_clear && !f->may_clear) || (called->narrows && !f->narrows);
                f->may_clear = f->may_clear || called->may_clear;
                f->narrows = f->narrows || called->narrows;
            }
        }
        ok = b2n_link(n, 0u) && b2n_protect(n, false);
    }
    if (!ok)
    {
        fprintf(stderr, "[exec] FAIL: no block of memory with the generated functions' native code\n");
    }
    return ok;
}

static void b2n_close(B2nNative* n)
{
    b2x_suite_close(&n->suite);
    wf_opt_ir_arena_destroy(&n->enc_arena);
    free(n->relocs);
    free(n->by_place);
    free(n->beside);
    for (uint32_t t = 0u; t < B2N_TARGETS; t += 1u)
    {
        free(n->funcs[t]);
    }
    if (n->block != NULL)
    {
        (void)munmap(n->block, BUSTER_B2N_BLOCK);
    }
    if (n->shared != NULL)
    {
        (void)munmap(n->shared, sizeof(B2nShared));
    }
}

// ---------------------------------------------------------------------------
// 3. A run
// ---------------------------------------------------------------------------

// Whether the native code's globals have every bit that the IR's run defines. WHOLE compares their pages' other bytes too,
// which nothing may write.
static enum B2nVerdict b2n_same_globals(B2nNative* n, bool whole)
{
    B2xPair* const p = &n->suite.pair;
    enum B2nVerdict v = B2N_MATCHES;
    for (uint32_t i = 0u; i < n->suite.globals && v == B2N_MATCHES; i += 1u)
    {
        const WfInterpObj* const o = &p->ir.objs[i];
        const uint8_t* const native = (const uint8_t*)(uintptr_t)o->page_base;
        const uint32_t first = (uint32_t)(o->base - o->page_base);
        const uint32_t from = whole ? 0u : first;
        const uint32_t to = whole ? o->mapped_bytes : first + o->size;
        const bool same = o->sh == NULL && memcmp(o->data + from, native + from, to - from) == 0;
        for (uint32_t k = from; k < to && !same && v == B2N_MATCHES; k += 1u)
        {
            const uint8_t undef = o->sh != NULL ? o->sh[k] : 0u;
            if (((o->data[k] ^ native[k]) & (uint8_t)~undef) != 0u)
            {
                const bool inside = k >= first && k < first + o->size;
                snprintf(p->why, sizeof(p->why), "global %u (size %u): byte %d is 0x%02x (undefined bits 0x%02x), %s 0x%02x", i, o->size, (int32_t)(k - first), native[k], undef,
                         inside ? "the IR has" : "and nothing may write there:", o->data[k]);
                v = inside ? B2N_DIFFERS : B2N_OUTSIDE;
            }
        }
    }
    return v;
}

// Puts ARGS where the calling convention has them, on a stack of the block's.
static void b2n_place_args(B2nNative* n, B2nCall* call, const WfInterpVal* args, uint32_t argc)
{
    uint8_t memory[128u * BUSTER_B2X_ARG_CAP];
    WfB2iAbi at = { 0u, 0u, 0u };
    bool asks = false; // for more than 16 bytes' alignment
    memset(memory, (int)(uint8_t)BUSTER_B2N_GARBAGE, sizeof(memory));
    memset(call, (int)(uint8_t)BUSTER_B2N_GARBAGE, offsetof(B2nCall, zmm));
    memset(call->zmm, BUSTER_B2N_UPPER, sizeof(call->zmm));
    for (uint32_t k = 0u; k < argc; k += 1u)
    {
        const WfB2iSpot s = wf_b2i_next_arg(&at, args[k].ty, WF_IR_ABI_NONE, 0u);
        const uint32_t bytes = wf_ir_type_bytes(args[k].ty);
        const WfB2iWide value = wf_b2i_untyped(&n->suite.pair.machine, &args[k]);
        const __uint128_t garbage = (__uint128_t)BUSTER_B2N_GARBAGE << 64 | BUSTER_B2N_GARBAGE;
        const __uint128_t mask = wf_b2i_mask(bytes);
        const __uint128_t bits = (wf_b2i_narrow(&value).v & mask) | (garbage & ~mask);
        asks = asks || (bytes > 16u && !s.in_regs);
        if (bytes > 16u)
        {
            memcpy(s.in_regs ? call->zmm[s.reg[0] - BUSTER_WF_B2_XMM_BASE] : memory + s.stack, value.v, bytes);
        }
        else if (!s.in_regs)
        {
            memcpy(memory + s.stack, &bits, bytes <= 8u ? 8u : 16u);
        }
        else if (s.reg[0] >= BUSTER_WF_B2_XMM_BASE)
        {
            memcpy(call->zmm[s.reg[0] - BUSTER_WF_B2_XMM_BASE], &bits, 16u);
        }
        else
        {
            call->gpr[s.reg[0]] = (uint64_t)bits;
            call->gpr[s.reg[1] != BUSTER_WF_B2_REG_NONE ? s.reg[1] : s.reg[0]] = (uint64_t)(s.reg[1] != BUSTER_WF_B2_REG_NONE ? bits >> 64 : bits);
        }
        n->shared->args[k] = bits & mask;
    }
    n->shared->argc = argc;
    // At a multiple of 64 for the vectors that ask for it, and otherwise at every multiple of 16 in turn: a function that needs more
    // has to see to it.
    const uint32_t room = ((at.stack + 63u) & ~63u) + (asks ? 0u : 16u * (uint32_t)(n->shared->runs % 4u));
    uint8_t* const rsp = n->block + BUSTER_B2N_STACK_AT + BUSTER_B2N_STACK_CAP - 64u - room;
    memcpy(rsp, memory, at.stack);
    memset(rsp - BUSTER_B2N_DIRTY, (int)(uint8_t)BUSTER_B2N_GARBAGE, BUSTER_B2N_DIRTY);
    call->rsp = (uint64_t)(uintptr_t)rsp;
    call->mxcsr = BUSTER_B2N_MXCSR;
}

// Whether everything that a call keeps is as BEFORE has it.
static bool b2n_kept(B2xPair* p, const B2nCall* before, const B2nCall* after)
{
    static const uint8_t kept[6] = { BUSTER_WF_B2_GPR_RBX, BUSTER_WF_B2_GPR_RBP, BUSTER_WF_B2_GPR_R12, BUSTER_WF_B2_GPR_R13, BUSTER_WF_B2_GPR_R14, BUSTER_WF_B2_GPR_R15 };
    const char* what = NULL;
    for (uint32_t k = 0u; k < sizeof(kept); k += 1u)
    {
        static const char* const names[6] = { "rbx", "rbp", "r12", "r13", "r14", "r15" };
        what = after->gpr[kept[k]] != before->gpr[kept[k]] ? names[k] : what;
    }
    uint16_t control = 0u;
    uint16_t tags = 0u;
    memcpy(&control, after->x87, sizeof(control));
    memcpy(&tags, after->x87 + 8u, sizeof(tags));
    what = after->rsp != before->rsp ? "rsp" : what;
    what = (after->mxcsr & ~0x3Fu) != BUSTER_B2N_MXCSR ? "the vector unit's mode" : what; // but for the flags that arithmetic sets
    what = control != BUSTER_B2N_X87_CONTROL ? "the x87 mode" : what;
    what = tags != 0xFFFFu ? "the empty x87 stack" : what;
    what = (after->flags & 0x400u) != 0u ? "the direction flag" : what;
    if (what != NULL)
    {
        snprintf(p->why, sizeof(p->why), "returns without %s as it was", what);
    }
    return what == NULL;
}

// Whether the upper halves are right after function FI returned, whose result has RESULT bytes, and at the calls that it made.
static bool b2n_right_uppers(B2nNative* n, uint32_t target, uint32_t fi, const B2nCall* after, uint32_t result)
{
    const B2nFunc* const f = &n->funcs[target][fi];
    const char* wrong = n->uppers_wrong;
    const bool at_call = wrong != NULL;
    if (wrong == NULL && result <= 16u)
    {
        const __m512i v_old = _mm512_set1_epi8(BUSTER_B2N_UPPER);
        const uint32_t ignore = n->has_avx512 ? 3u : 0xF3u;
        uint32_t kept = 0xFFu;
        uint32_t clear = 0xFFu;
        uint32_t either = 0xFFu;
        for (uint32_t r = 0u; r < 16u; r += 1u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)after->zmm[r]);
            const uint32_t same = _mm512_cmpeq_epi64_mask(v, v_old) | ignore;
            const uint32_t zero = _mm512_testn_epi64_mask(v, v) | ignore;
            kept &= same;
            clear &= zero;
            either &= same | zero;
        }
        wrong = b2n_judge_uppers(f, f, kept == 0xFFu, clear == 0xFFu, either == 0xFFu);
    }
    if (wrong != NULL)
    {
        snprintf(n->suite.pair.why, sizeof(n->suite.pair.why), "%s %s", at_call ? "calls" : "returns", wrong);
    }
    return wrong == NULL;
}

// Copies the thread-local objects from the block to this thread, or BACK.
static void b2n_thread_copy(B2nNative* n, bool back)
{
    for (uint32_t k = 0u; k < 2u; k += 1u)
    {
        uint8_t* const in_block = (uint8_t*)(uintptr_t)n->thread_objs[k]->base;
        memcpy(back ? in_block : b2n_thread[k], back ? b2n_thread[k] : in_block, BUSTER_B2N_THREAD_BYTES);
    }
}

// Calls function SYM's code for TARGET after its run as IR, and compares.
static enum B2nVerdict b2n_call(B2nNative* n, uint32_t target, uint32_t sym, const WfInterpVal* args, uint32_t argc)
{
    B2xPair* const p = &n->suite.pair;
    const WfOptFunc* const fn = &n->suite.mod.funcs[n->suite.mod.syms[sym].func_idx];
    const uint8_t ty = fn->ret_ty;
    const uint32_t bytes = wf_ir_type_bytes(ty);
    enum B2nVerdict v = B2N_REGISTERS;
    B2nCall call;
    b2n_place_args(n, &call, args, argc);
    call.target = (uint64_t)(uintptr_t)n->block + n->funcs[target][n->suite.mod.syms[sym].func_idx].at;
    call.wants_st0 = ty == WF_IR_TY_F80 ? 1u : 0u;
    const B2nCall before = call;
    n->running = n->suite.mod.syms[sym].func_idx;
    n->uppers_wrong = NULL;
    b2n_thread_copy(n, false);
    if (n->has_avx512)
    {
        b2n_enter(&call);
    }
    else
    {
        b2n_enter_v3(&call);
    }
    b2n_thread_copy(n, true);
    if (b2n_kept(p, &before, &call) && b2n_right_uppers(n, target, n->running, &call, bytes))
    {
        const bool wide = wf_ir_type_is_wide_vec(ty);
        const uint8_t defined[64] = { 0u };
        WfB2iVal value = wf_b2i_const(call.gpr[BUSTER_WF_B2_GPR_RAX]);
        value.v |= ty == WF_IR_TY_I128 ? (__uint128_t)call.gpr[BUSTER_WF_B2_GPR_RDX] << 64 : 0u;
        if (ty == WF_IR_TY_F80 || wf_b2i_is_sse(ty))
        {
            memcpy(&value.v, ty == WF_IR_TY_F80 ? call.st0 : call.zmm[0], 16u);
        }
        const WfInterpVal typed = wide ? wf_b2i_typed_bytes(&p->machine, call.zmm[0], defined, ty, bytes) : wf_b2i_typed(&p->machine, value, ty);
        // Callers that clang compiles take a narrow result as extended to 32 bits, with its sign where the IR says so.
        const uint32_t unused = ty == WF_IR_TY_I1 || ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16 ? 32u - 8u * bytes : 0u;
        const uint32_t high = (uint32_t)value.v << unused;
        const uint32_t extended = n->funcs[target][n->suite.mod.syms[sym].func_idx].is_signed ? (uint32_t)((int32_t)high >> unused) : high >> unused;
        wf_interp_set_result(&p->machine_res, &typed);
        if (unused != 0u && (uint32_t)value.v != extended)
        {
            snprintf(p->why, sizeof(p->why), "returns 0x%x, where the result extended to 32 bits is 0x%x", (uint32_t)value.v, extended);
            v = B2N_DIFFERS;
        }
        else if (!p->machine_res.ok)
        {
            snprintf(p->why, sizeof(p->why), "%s", p->machine_res.msg);
            v = B2N_DIFFERS;
        }
        else
        {
            v = b2x_same_result(p) ? b2n_same_globals(n, false) : B2N_DIFFERS;
        }
    }
    return v;
}

// Case C's code for TARGET over its inputs, CAP of them at most, until one doesn't match.
static enum B2nVerdict b2n_run_case(B2nNative* n, uint32_t target, const B2xCase* c, uint32_t cap)
{
    B2xSuite* const s = &n->suite;
    B2xInput in;
    enum B2nVerdict v = B2N_MATCHES;
    b2x_input_open(&in, s, c, cap);
    s->pair.why[0] = '\0';
    b2x_ready(s);
    b2n_ready(n);
    for (uint32_t i = 0u; i < in.count && v == B2N_MATCHES; i += 1u)
    {
        WfInterpVal args[BUSTER_B2X_ARG_CAP];
        if (b2x_input_next(&in, i, args))
        {
            wf_interp_call(&s->pair.ir, in.sym, args, in.argc);
            if (s->pair.ir_res.ok)
            {
                v = b2n_call(n, target, in.sym, args, in.argc);
            }
            else
            {
                snprintf(s->pair.why, sizeof(s->pair.why), "the IR interpreter refuses it: %s", s->pair.ir_res.msg);
                v = B2N_DIFFERS;
            }
            n->shared->runs += 1u;
            if (v == B2N_MATCHES)
            {
                b2x_reset_both(s);
            }
            else
            {
                b2x_add_args(&s->pair, args, in.argc);
            }
        }
    }
    return v == B2N_MATCHES ? b2n_same_globals(n, true) : v;
}

static uint32_t b2n_func_of(const B2nNative* n, uint32_t at)
{
    return n->suite.mod.syms[n->suite.gen.cases[at].sym].func_idx;
}

static const char* b2n_target_name(uint32_t target)
{
    static const char* const names[B2N_TARGETS] = { "native code", "native code for baseline x86-64", "native code with other vector registers" };
    return names[target];
}

// The child: runs every STEP-th case from FIRST to before LAST that has code, and never returns.
static void b2n_child(B2nNative* n, uint32_t first, uint32_t last, uint32_t step, uint32_t cap, bool quiet)
{
    static const int fatal[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGPROF, SIGABRT };
    const struct itimerval limit = { .it_value = { .tv_sec = BUSTER_B2N_SECONDS } };
    for (uint32_t k = 0u; k < sizeof(fatal) / sizeof(fatal[0]); k += 1u)
    {
        // A sanitizer has handlers of its own, which would end the process without the signal.
        (void)signal(fatal[k], SIG_DFL);
    }
    // A crash is an answer here. Where a program saves core dumps, as on GitHub's runners, each would hand it all of this process's memory
    // first, which takes seconds.
    (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    b2n_printing = &n->suite.pair.machine.st;
    b2n_running = n;
    for (uint32_t i = first; i < last; i += step)
    {
        const uint32_t fi = b2n_func_of(n, i);
        enum B2nVerdict v = B2N_MATCHES;
        n->shared->at = i;
        for (uint32_t t = 0u; t < B2N_TARGETS && v == B2N_MATCHES; t += 1u)
        {
            const B2nFunc* const f = &n->funcs[t][fi];
            if (f->refused == NULL && !f->same)
            {
                n->shared->target = t;
                (void)setitimer(ITIMER_PROF, &limit, NULL);
                v = b2n_run_case(n, t, &n->suite.gen.cases[i], cap);
                n->shared->counts[v] += 1u;
                if (v != B2N_MATCHES && !quiet)
                {
                    fprintf(stderr, "[exec] FAIL: %s as %s: %s\n", n->suite.gen.cases[i].name, b2n_target_name(t), n->suite.pair.why);
                }
            }
        }
    }
    n->shared->done = true;
    // Without the parent's exit handlers, a sanitizer's search for leaks among them.
    _exit(0);
}

// Runs every STEP-th case from FIRST to before LAST in a child, and in another one behind each that ends it. How many of each verdict
// there are is in n->shared.
static void b2n_run(B2nNative* n, uint32_t first, uint32_t last, uint32_t step, uint32_t cap, bool quiet)
{
    memset(n->shared, 0, sizeof(*n->shared));
    for (uint32_t from = first; from < last;)
    {
        if (n->shared->counts[B2N_CRASHES] == BUSTER_B2N_CRASHES)
        {
            fprintf(stderr, "[exec] FAIL: %u processes have ended, so the functions from %s on don't run\n", BUSTER_B2N_CRASHES, n->suite.gen.cases[from].name);
            break;
        }
        n->shared->at = from;
        n->shared->done = false;
        (void)fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            b2n_child(n, from, last, step, cap, quiet);
        }
        int status = -1;
        const bool waited = child > 0 && waitpid(child, &status, 0) == child;
        if (waited && WIFEXITED(status) && WEXITSTATUS(status) == 0 && n->shared->done)
        {
            from = last;
        }
        else
        {
            const uint32_t at = n->shared->at;
            n->shared->counts[B2N_CRASHES] += 1u;
            if (!quiet)
            {
                fprintf(stderr, "[exec] FAIL: %s as %s ends its process (%s %d); arguments", n->suite.gen.cases[at].name, b2n_target_name(n->shared->target),
                        !waited ? "no process" : WIFSIGNALED(status) ? "signal" : "status", !waited ? 0 : WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
                for (uint32_t k = 0u; k < n->shared->argc; k += 1u)
                {
                    fprintf(stderr, " 0x%llx", (unsigned long long)n->shared->args[k]);
                }
                fprintf(stderr, "\n");
            }
            from = waited ? at + step : last;
        }
    }
}

// Memory for the counts of COUNT processes and their children, or NULL.
static B2nShared* b2n_share(uint32_t count)
{
    void* const at = mmap(NULL, count * sizeof(B2nShared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    return at != MAP_FAILED ? (B2nShared*)at : NULL;
}

// As b2n_run for all the cases, in a process for each CPU, with the sums in n->shared. False, with a message, if one doesn't finish.
static bool b2n_run_shares(B2nNative* n, uint32_t cap)
{
    const uint32_t workers = b2x_workers();
    B2nShared* const shares = b2n_share(workers);
    B2nShared* const sums = n->shared;
    pid_t pids[BUSTER_B2X_WORKERS] = { 0 };
    bool ok = shares != NULL;
    memset(sums, 0, sizeof(*sums));
    for (uint32_t w = 0u; w < workers && ok; w += 1u)
    {
        (void)fflush(NULL);
        pids[w] = fork();
        if (pids[w] == 0)
        {
            n->shared = &shares[w];
            b2n_run(n, w, n->suite.gen.count, workers, cap, false);
            _exit(0);
        }
    }
    for (uint32_t w = 0u; w < workers && shares != NULL; w += 1u)
    {
        int status = 0;
        const bool ended = b2x_ended_well(pids[w], &status);
        if (!ended)
        {
            fprintf(stderr, "[exec] FAIL: process %u of %u, which runs every %uth function's code, ended with wait status 0x%x\n", w, workers, workers, (unsigned)status);
        }
        ok = ok && ended;
        sums->runs += shares[w].runs;
        for (uint32_t v = 0u; v < B2N_VERDICTS; v += 1u)
        {
            sums->counts[v] += shares[w].counts[v];
        }
    }
    if (shares != NULL)
    {
        (void)munmap(shares, workers * sizeof(B2nShared));
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 4. The suite
// ---------------------------------------------------------------------------

// Why functions have no code, and of how many that is so for each target: K-Emit refuses them, since B1 makes no such
// operation from C. A number that changes says that K-Emit takes other functions than before, or that the cases are others:
// look at the functions, which are printed then, before changing it.
typedef struct B2nRefusal B2nRefusal;
struct B2nRefusal
{
    const char* why;
    uint32_t count;
};

static const B2nRefusal b2n_refusals[] = {
    { "an operation the scalar path doesn't expand", 14u }, // conversions of unsigned integers, and fused multiply-add
    { "a shift narrower than 32 bits", 2u },
    { "a local aligned to more than 16 bytes", 1u },
    { "a long double operation the scalar path doesn't expand", 1u },
    { "a switch on an index narrower than 32 bits", 3u }, // one, and its twins with homes
};
#define BUSTER_B2N_REFUSALS ((uint32_t)(sizeof(b2n_refusals) / sizeof(b2n_refusals[0])))

// Whether the functions without code are those that b2n_refusals counts, and their twins with wide values, and prints them.
static bool b2n_check_refusals(const B2nNative* n)
{
    const B2xGen* const g = &n->suite.gen;
    bool ok = true;
    for (uint32_t t = 0u; t < B2N_TARGETS; t += 1u)
    {
        uint32_t counts[BUSTER_B2N_REFUSALS] = { 0u };
        uint32_t others = 0u;
        uint32_t sha = 0u;
        uint32_t avx512 = 0u;
        for (uint32_t c = 0u; c < g->count; c += 1u)
        {
            const char* const why = b2n_code(n, t, b2n_func_of(n, c))->refused;
            const char* const original = g->cases[c].beside != 0u ? b2n_code(n, t, b2n_func_of(n, g->cases[c].beside - 1u))->refused : why;
            const bool avx512_twin = g->cases[c].beside != 0u && why != NULL && strcmp(why, BUSTER_B2N_NO_AVX512) == 0 && original == NULL;
            if (!avx512_twin && ((why == NULL) != (original == NULL) || (why != NULL && strcmp(why, original) != 0)))
            {
                fprintf(stderr, "[exec] FAIL: %s as %s: %s, but without its wide values: %s\n", g->cases[c].name, b2n_target_name(t), why != NULL ? why : "there is some",
                        original != NULL ? original : "there is some");
                ok = false;
            }
        }
        for (uint32_t fi = 0u; fi < n->suite.mod.func_count; fi += 1u)
        {
            const char* const why = n->beside[fi] != 0u ? NULL : b2n_code(n, t, fi)->refused;
            const bool lacks_sha = why != NULL && strcmp(why, BUSTER_B2N_NO_SHA) == 0;
            const bool lacks_avx512 = why != NULL && strcmp(why, BUSTER_B2N_NO_AVX512) == 0;
            bool known = why == NULL || lacks_sha || lacks_avx512;
            for (uint32_t k = 0u; k < BUSTER_B2N_REFUSALS && !known; k += 1u)
            {
                known = strcmp(why, b2n_refusals[k].why) == 0;
                counts[k] += known ? 1u : 0u;
            }
            sha += lacks_sha ? 1u : 0u;
            avx512 += lacks_avx512 ? 1u : 0u;
            others += known ? 0u : 1u;
        }
        bool same = others == 0u;
        for (uint32_t k = 0u; k < BUSTER_B2N_REFUSALS; k += 1u)
        {
            same = same && counts[k] == b2n_refusals[k].count;
            if (t == 0u)
            {
                printf("[exec]   no code: %3u with %s\n", counts[k], b2n_refusals[k].why);
            }
        }
        if (t == 0u && sha != 0u)
        {
            printf("[exec]   no code: %3u with %s\n", sha, BUSTER_B2N_NO_SHA);
        }
        if (t == 0u && avx512 != 0u)
        {
            printf("[exec]   no code: %3u with %s\n", avx512, BUSTER_B2N_NO_AVX512);
        }
        for (uint32_t fi = 0u; fi < n->suite.mod.func_count && !same; fi += 1u)
        {
            const char* const why = b2n_code(n, t, fi)->refused;
            if (why != NULL && n->beside[fi] == 0u)
            {
                fprintf(stderr, "[exec] FAIL: other functions than b2n_refusals counts have no %s: %s: %s\n", b2n_target_name(t),
                        wf_opt_mod_sym_name(&n->suite.mod, n->suite.mod.funcs[fi].sym_id), why);
            }
        }
        ok = ok && same;
    }
    return ok;
}

#define BUSTER_B2N_PLANTED 8u // functions for each kind of mistake

// Whether a wrong operation in case C shows, whatever it is: the function has one block and only computes what it returns. A
// random one computes values that a later row can hide.
static bool b2n_shows_operations(const B2xCase* c, const WfOptFunc* fn)
{
    bool shows = c->inputs != B2X_RANDOM && fn->block_count == 1u && fn->ret_ty != WF_IR_TY_VOID;
    for (uint32_t i = 0u; i < fn->inst_count && shows; i += 1u)
    {
        const uint8_t op = fn->insts[i].op;
        shows = op == WF_IR_OP_PARAM || op == WF_IR_OP_RET || (wf_ir_op_traits[op] & WF_IR_TR_PURE) != 0u;
    }
    return shows;
}

// Whether function FI of case C shows mistake PLANT, wherever b2n_plant puts it.
static bool b2n_shows(const B2nNative* n, const B2xCase* c, uint32_t fi, uint32_t plant)
{
    const B2nFunc* const f = &n->funcs[0][fi];
    const WfOptFunc* const fn = &n->suite.mod.funcs[fi];
    bool shows = f->refused == NULL;
    if (plant == B2N_PLANT_OPERATION)
    {
        shows = shows && b2n_shows_operations(c, fn);
    }
    else if (plant == B2N_PLANT_CLEARED)
    {
        shows = shows && !f->dirties && !f->may_clear;
    }
    else if (plant == B2N_PLANT_SLOT || plant == B2N_PLANT_HALF)
    {
        // A scalar's register is saved whole as well, and may lose what is above it.
        shows = shows && f->wide_slots > 1u && b2n_only_wide(fn);
    }
    else if (plant == B2N_PLANT_UNCLEARED)
    {
        // An instruction on 16 bytes, or a function that it calls, may have cleared the upper halves already.
        shows = shows && !f->narrows;
    }
    else if (plant >= B2N_PLANT_VECTOR)
    {
        // As for tests/compiler/opt/b2_exec.c's faults: elsewhere a later row, a dead loop home, or the few inputs of a
        // twin beside wide values can hide what a vector operation gives.
        shows = shows && c->inputs != B2X_RANDOM && c->inputs != B2X_LOOP && c->of == 0u && c->beside == 0u &&
                (plant != B2N_PLANT_THIRD || fn->block_count == 1u);
    }
    for (uint32_t i = 0u; i < fn->inst_count && shows; i += 1u)
    {
        const WfOptInst* const in = &fn->insts[i];
        const bool pairs = (in->op == WF_IR_OP_VEC_LOAD || in->op == WF_IR_OP_VEC_STORE) &&
                           wf_ir_vec_lanes[wf_ir_vec_what(wf_ir_aux_lo(fn->aux[i].imm_u64))] * 2u == wf_ir_type_bytes(in->op == WF_IR_OP_VEC_LOAD ? in->ty : fn->insts[in->op1].ty);
        switch (plant)
        {
            case B2N_PLANT_UNCLEARED: shows = in->op != WF_IR_OP_CALL && in->op != WF_IR_OP_CALL_IND; break;
            case B2N_PLANT_SLOT:
            case B2N_PLANT_HALF: shows = in->op != WF_IR_OP_VEC_STORE && in->op != WF_IR_OP_VEC_SCATTER; break; // whose other lanes go nowhere
            case B2N_PLANT_CONSTANT: shows = in->op != WF_IR_OP_ALLOCA; break; // what stays in the frame isn't compared
            case B2N_PLANT_MASK: shows = !pairs; break; // with two lanes, two masks are often one
            case B2N_PLANT_ZEROS: shows = in->op != WF_IR_OP_VEC_GATHER || fn->insts[in->op2].op != WF_IR_OP_ICONST; break; // of every lane: no old value stays
            case B2N_PLANT_FORM: shows = in->op != WF_IR_OP_VEC_TER || (in->op0 != in->op1 && in->op0 != in->op2 && in->op1 != in->op2); break; // else the two are one
            default: break;
        }
    }
    return shows;
}

// Plants each kind of mistake in functions all over the suite, one at a time, and runs them. Each must be found, and as what it
// is. With EVERY, all functions of which b2n_shows says that they show it get one: a new function moves the others' numbers, so that
// eight others are picked.
static bool b2n_faults(B2nNative* n, uint32_t inputs, bool every)
{
    static const char* const names[B2N_PLANTS] = {
        [B2N_PLANT_OPERATION] = "SUB for ADD",
        [B2N_PLANT_REGISTER] = "rbx not put back",
        [B2N_PLANT_BESIDE] = "a store right behind a global",
        [B2N_PLANT_PAGE] = "a store to the page behind it",
        [B2N_PLANT_UNCLEARED] = "no vzeroupper at the return",
        [B2N_PLANT_CLEARED] = "a needless vzeroupper",
        [B2N_PLANT_SLOT] = "a store to the next wide slot",
        [B2N_PLANT_HALF] = "16 bytes of a wide value stored",
        [B2N_PLANT_VECTOR] = "SUB for ADD of vectors",
        [B2N_PLANT_LOWER] = "the other half of a vector",
        [B2N_PLANT_THIRD] = "a result over its operand",
        [B2N_PLANT_CONSTANT] = "half of a wide constant",
        [B2N_PLANT_MASK] = "another mask",
        [B2N_PLANT_UNMASKED] = "no mask",
        [B2N_PLANT_TEST] = "masks tested the wrong way round",
        [B2N_PLANT_ORDER] = "another order of a comparison",
        [B2N_PLANT_LANES] = "no mask moved to k7",
        [B2N_PLANT_ZEROS] = "a gather over an old value",
        [B2N_PLANT_SCALE] = "another scale of an index",
        [B2N_PLANT_FORM] = "another operand written over",
        [B2N_PLANT_SIGN] = "the other kind of integers",
        [B2N_PLANT_APART] = "a result elsewhere, for K-Emit",
        [B2N_PLANT_NUMBER] = "a wrong operand, for K-Emit",
    };
    static const enum B2nVerdict wanted[B2N_PLANTS] = {
        [B2N_PLANT_OPERATION] = B2N_DIFFERS,
        [B2N_PLANT_REGISTER] = B2N_REGISTERS,
        [B2N_PLANT_BESIDE] = B2N_OUTSIDE,
        [B2N_PLANT_PAGE] = B2N_CRASHES,
        [B2N_PLANT_UNCLEARED] = B2N_REGISTERS,
        [B2N_PLANT_CLEARED] = B2N_REGISTERS,
        [B2N_PLANT_SLOT] = B2N_DIFFERS,
        [B2N_PLANT_HALF] = B2N_DIFFERS,
        [B2N_PLANT_VECTOR] = B2N_DIFFERS,
        [B2N_PLANT_LOWER] = B2N_DIFFERS,
        [B2N_PLANT_THIRD] = B2N_DIFFERS,
        [B2N_PLANT_CONSTANT] = B2N_DIFFERS,
        [B2N_PLANT_MASK] = B2N_DIFFERS,
        [B2N_PLANT_UNMASKED] = B2N_DIFFERS,
        [B2N_PLANT_TEST] = B2N_DIFFERS,
        [B2N_PLANT_ORDER] = B2N_DIFFERS,
        [B2N_PLANT_LANES] = B2N_DIFFERS,
        [B2N_PLANT_ZEROS] = B2N_DIFFERS,
        [B2N_PLANT_SCALE] = B2N_DIFFERS,
        [B2N_PLANT_FORM] = B2N_DIFFERS,
        [B2N_PLANT_SIGN] = B2N_DIFFERS,
    };
    bool ok = true;
    for (uint32_t plant = B2N_PLANT_NONE + 1u; plant < B2N_PLANTS; plant += 1u)
    {
        const bool needs_avx512 = (plant >= B2N_PLANT_MASK && plant <= B2N_PLANT_SCALE) || plant == B2N_PLANT_SIGN;
        if (!n->has_avx512 && needs_avx512)
        {
            printf("[exec]   planted in native code %-29s SKIP (processor lacks AVX-512)\n", names[plant]);
        }
        else
        {
            uint32_t planted = 0u;
            uint32_t seen = 0u;
            // A step that has no factor in common with the number of cases reaches all of them.
            for (uint32_t k = 0u; k < n->suite.gen.count && (every || planted < BUSTER_B2N_PLANTED); k += 1u)
            {
                const uint32_t i = (uint32_t)(((uint64_t)k * 1009u + plant) % n->suite.gen.count);
                const uint32_t fi = b2n_func_of(n, i);
                const B2nFunc was = n->funcs[0][fi];
                const uint32_t text_used = n->text_used;
                const uint32_t consts_used = n->consts_used;
                const uint32_t reloc_count = n->reloc_count;
                if (b2n_shows(n, &n->suite.gen.cases[i], fi, plant) && b2n_protect(n, true))
                {
                    const char* const why = b2n_compile(n, 0u, fi, (enum B2nPlant)plant);
                    if (plant == B2N_PLANT_APART || plant == B2N_PLANT_NUMBER)
                    {
                        const bool refused = why != NULL && strcmp(why, "a vector operation that does not write over its first operand") == 0;
                        planted += why == NULL || refused ? 1u : 0u;
                        seen += refused ? 1u : 0u;
                    }
                    else if (why == NULL && b2n_link(n, reloc_count) && b2n_protect(n, false))
                    {
                        // What its callees do to upper halves was found with the whole module.
                        n->funcs[0][fi].may_clear = was.may_clear;
                        n->funcs[0][fi].narrows = was.narrows;
                        planted += 1u;
                        b2n_run(n, i, i + 1u, 1u, inputs, true);
                        // A lane that must not be touched can be on a page that isn't there, and a wrong index leads to one.
                        if (n->shared->counts[wanted[plant]] == 1u || (plant >= B2N_PLANT_VECTOR && n->shared->counts[B2N_CRASHES] == 1u))
                        {
                            seen += 1u;
                        }
                        else
                        {
                            fprintf(stderr, "[exec] FAIL: %s in %s isn't found\n", names[plant], n->suite.gen.cases[i].name);
                        }
                    }
                    n->funcs[0][fi] = was;
                    n->text_used = text_used;
                    n->consts_used = consts_used;
                    n->reloc_count = reloc_count;
                }
            }
            printf("[exec]   planted in native code %-29s %2u, found %2u\n", names[plant], planted, seen);
            ok = ok && planted >= BUSTER_B2N_PLANTED && seen == planted;
        }
    }
    return b2n_protect(n, false) && ok; // the last function may have had no place for the mistake
}

// Runs the code of ret_f80_tinier for ret_f80_tiny, whose results differ from its own in the exponent alone.
static bool b2n_fault_exponent(B2nNative* n, uint32_t inputs)
{
    uint32_t at[2] = { UINT32_MAX, UINT32_MAX };
    for (uint32_t i = 0u; i < n->suite.gen.count; i += 1u)
    {
        at[0] = strcmp(n->suite.gen.cases[i].name, "ret_f80_tiny") == 0 ? i : at[0];
        at[1] = strcmp(n->suite.gen.cases[i].name, "ret_f80_tinier") == 0 ? i : at[1];
    }
    bool seen = false;
    if (at[0] != UINT32_MAX && at[1] != UINT32_MAX)
    {
        B2nFunc* const f = &n->funcs[0][b2n_func_of(n, at[0])];
        const B2nFunc was = *f;
        *f = n->funcs[0][b2n_func_of(n, at[1])];
        b2n_run(n, at[0], at[0] + 1u, 1u, inputs, true);
        seen = f->refused == NULL && n->shared->counts[B2N_DIFFERS] == 1u;
        *f = was;
    }
    printf("[exec]   planted in native code %-29s %2u, found %2u\n", "a long double's exponent", 1u, seen ? 1u : 0u);
    if (!seen)
    {
        fprintf(stderr, "[exec] FAIL: the code of ret_f80_tinier in ret_f80_tiny isn't found\n");
    }
    return seen;
}

#include "b2_native_as.c"

// Every generated function of MADE, which this closes, as native code over INPUTS inputs at most and, with FAULTS, with mistakes
// in some, or with EVERY in all that show them.
static bool b2n_run_suite(const B2xSuite* made, uint32_t inputs, bool faults, bool every)
{
    B2nNative* const n = (B2nNative*)calloc(1u, sizeof(B2nNative));
    const uint64_t t0 = b2x_now_ns();
    bool ok = n != NULL && b2n_open(n, made);
    if (ok)
    {
        const uint64_t t1 = b2x_now_ns();
        uint32_t again[B2N_TARGETS] = { 0u };
        for (uint32_t i = 0u; i < n->suite.gen.count * B2N_TARGETS; i += 1u)
        {
            const B2nFunc* const f = &n->funcs[i % B2N_TARGETS][b2n_func_of(n, i / B2N_TARGETS)];
            again[i % B2N_TARGETS] += f->refused == NULL && !f->same ? 1u : 0u;
        }
        // GNU as and the planted mistakes have processes of their own, beside the run.
        (void)fflush(NULL);
        const pid_t features = fork();
        if (features == 0)
        {
            exit(b2n_check_features(n) ? 0 : 1);
        }
        const pid_t planted = faults ? fork() : 0;
        if (faults && planted == 0)
        {
            n->shared = b2n_share(1u);
            exit(n->shared != NULL && b2n_faults(n, inputs, every) && b2n_fault_exponent(n, inputs) ? 0 : 1);
        }
        const bool finished = b2n_run_shares(n, inputs);
        const uint32_t* const counts = n->shared->counts;
        printf("[exec] native: %u functions, %u of them also for baseline x86-64 and %u with other vector registers, over %llu inputs: %u match the IR, %u differ, %u lose a register or a mode, %u write beside a global, %u crash (%.0f ms, and %.0f ms to compile)\n",
               n->suite.gen.count, again[B2N_TARGET_BASELINE], again[B2N_TARGET_SWAPPED], (unsigned long long)n->shared->runs, counts[B2N_MATCHES], counts[B2N_DIFFERS], counts[B2N_REGISTERS], counts[B2N_OUTSIDE],
               counts[B2N_CRASHES], (double)(b2x_now_ns() - t1) / 1e6, (double)(t1 - t0) / 1e6);
        if (n->gotos < 4u)
        {
            fprintf(stderr, "[exec] FAIL: %u codes of goto_loop and goto_frame have their jumps, at least 4 should\n", n->gotos);
        }
        const uint32_t expected = again[B2N_TARGET_FULL] + again[B2N_TARGET_BASELINE] + again[B2N_TARGET_SWAPPED];
        int status = 0;
        ok = finished && counts[B2N_MATCHES] == expected && counts[B2N_DIFFERS] + counts[B2N_REGISTERS] + counts[B2N_OUTSIDE] + counts[B2N_CRASHES] == 0u;
        if (counts[B2N_MATCHES] != expected)
        {
            fprintf(stderr, "[exec] FAIL: %u of the %u codes that there are match\n", counts[B2N_MATCHES], expected);
        }
        ok = n->gotos >= 4u && ok;
        ok = b2n_check_refusals(n) && ok;
        ok = b2x_ended_well(features, &status) && ok;
        ok = (!faults || b2x_ended_well(planted, &status)) && ok;
    }
    if (n != NULL)
    {
        b2n_close(n);
    }
    free(n);
    return ok;
}

// Prints function NAME's native code, runs it and says what became of it. True when it matches.
static bool b2n_show(const char* name)
{
    B2nNative* const n = (B2nNative*)calloc(1u, sizeof(B2nNative));
    B2xSuite* const s = (B2xSuite*)calloc(1u, sizeof(B2xSuite));
    bool ok = n != NULL && s != NULL && b2x_suite_make(s, 1u) && b2n_open(n, s);
    free(s);
    for (uint32_t i = 0u; ok && i < n->suite.gen.count; i += 1u)
    {
        if (strcmp(n->suite.gen.cases[i].name, name) == 0)
        {
            for (uint32_t t = 0u; t < B2N_TARGETS; t += 1u)
            {
                const B2nFunc* const f = &n->funcs[t][b2n_func_of(n, i)];
                printf("[exec] %s: %s", b2n_target_name(t), f->refused != NULL ? "none, for it has " : f->same ? "the same" : "");
                printf("%s", f->refused != NULL ? f->refused : "");
                for (uint32_t k = 0u; k < f->bytes && f->refused == NULL && !f->same; k += 1u)
                {
                    printf("%s0x%02x", k == 0u ? "" : " ", n->block[f->at + k]);
                }
                printf("\n");
            }
            b2n_run(n, i, i + 1u, 1u, BUSTER_B2X_RUN_CAP, false);
            const uint32_t* const counts = n->shared->counts;
            ok = counts[B2N_DIFFERS] + counts[B2N_REGISTERS] + counts[B2N_OUTSIDE] + counts[B2N_CRASHES] == 0u;
            printf("[exec] %s as native code %s after %llu inputs\n", name, !ok ? "does something else" : counts[B2N_MATCHES] != 0u ? "matches" : "doesn't run",
                   (unsigned long long)n->shared->runs);
        }
    }
    if (n != NULL)
    {
        b2n_close(n);
    }
    free(n);
    return ok;
}
