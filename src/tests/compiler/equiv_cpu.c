// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// eq_step against the processor, for wf_equiv (#6249), which includes this file.
//
// Takes instructions from the objects that the compilers made, one of each form: the same name, kinds and widths of operands,
// addressing and sizes of constants. Runs the real bytes of each on numbers at the edges and on random ones, and eq_step on the
// same numbers: once as constants, and once as unknowns whose terms then get their values (eq_value_terms). All registers,
// the flags that eq_step says are defined, and the memory around the operands must be the same. All registers get new numbers
// each time, so an instruction can't depend on one that eq_step doesn't know of.
//
// Calls, jumps, system calls and atomic operations are not for eq_step, so they aren't tested here.
#pragma once

#include <cpuid.h>
#include <immintrin.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>

#define BUSTER_EQ_CPU_AREA UINT64_C(0x20000000) // where the operands in memory are
#define BUSTER_EQ_CPU_BYTES 65536u
#define BUSTER_EQ_CPU_WINDOW 512u // around their middle, which is compared
#define BUSTER_EQ_CPU_FORMS 65536u // a power of two
#define BUSTER_EQ_CPU_RUNS 48u     // of each form
#define BUSTER_EQ_CPU_WIDE_RUNS 12u // of a vector instruction's, whose many lanes are as many tests

// What eq_cpu_run loads and stores. It is in no register's way.
typedef struct EqCpu EqCpu;
struct EqCpu
{
    uint64_t r[16];
    uint64_t x[16][2];
    uint64_t flags;
    uint64_t code;
    uint64_t back;
    uint64_t stack;
};

extern EqCpu eq_cpu __attribute__((visibility("hidden")));
extern void eq_cpu_run(void) __attribute__((visibility("hidden")));
extern const uint8_t eq_cpu_back[] __attribute__((visibility("hidden")));

__asm__(".local eq_cpu\n"
        ".comm eq_cpu,512,64\n"
        ".text\n"
        ".type eq_cpu_run,@function\n"
        ".globl eq_cpu_run\n"
        ".hidden eq_cpu_run\n"
        "eq_cpu_run:\n"
        "    pushq %rbx\n    pushq %rbp\n    pushq %r12\n    pushq %r13\n    pushq %r14\n    pushq %r15\n"
        "    movq %rsp, eq_cpu+408(%rip)\n"
        "    movups eq_cpu+128(%rip), %xmm0\n    movups eq_cpu+144(%rip), %xmm1\n    movups eq_cpu+160(%rip), %xmm2\n    movups eq_cpu+176(%rip), %xmm3\n"
        "    movups eq_cpu+192(%rip), %xmm4\n    movups eq_cpu+208(%rip), %xmm5\n    movups eq_cpu+224(%rip), %xmm6\n    movups eq_cpu+240(%rip), %xmm7\n"
        "    movups eq_cpu+256(%rip), %xmm8\n    movups eq_cpu+272(%rip), %xmm9\n    movups eq_cpu+288(%rip), %xmm10\n    movups eq_cpu+304(%rip), %xmm11\n"
        "    movups eq_cpu+320(%rip), %xmm12\n    movups eq_cpu+336(%rip), %xmm13\n    movups eq_cpu+352(%rip), %xmm14\n    movups eq_cpu+368(%rip), %xmm15\n"
        "    pushq eq_cpu+384(%rip)\n    popfq\n"
        "    movq eq_cpu+0(%rip), %rax\n    movq eq_cpu+8(%rip), %rcx\n    movq eq_cpu+16(%rip), %rdx\n    movq eq_cpu+24(%rip), %rbx\n"
        "    movq eq_cpu+32(%rip), %rsp\n    movq eq_cpu+40(%rip), %rbp\n    movq eq_cpu+48(%rip), %rsi\n    movq eq_cpu+56(%rip), %rdi\n"
        "    movq eq_cpu+64(%rip), %r8\n    movq eq_cpu+72(%rip), %r9\n    movq eq_cpu+80(%rip), %r10\n    movq eq_cpu+88(%rip), %r11\n"
        "    movq eq_cpu+96(%rip), %r12\n    movq eq_cpu+104(%rip), %r13\n    movq eq_cpu+112(%rip), %r14\n    movq eq_cpu+120(%rip), %r15\n"
        "    jmpq *eq_cpu+392(%rip)\n"
        ".globl eq_cpu_back\n"
        ".hidden eq_cpu_back\n"
        "eq_cpu_back:\n"
        "    movq %rax, eq_cpu+0(%rip)\n    movq %rcx, eq_cpu+8(%rip)\n    movq %rdx, eq_cpu+16(%rip)\n    movq %rbx, eq_cpu+24(%rip)\n"
        "    movq %rsp, eq_cpu+32(%rip)\n    movq %rbp, eq_cpu+40(%rip)\n    movq %rsi, eq_cpu+48(%rip)\n    movq %rdi, eq_cpu+56(%rip)\n"
        "    movq %r8, eq_cpu+64(%rip)\n    movq %r9, eq_cpu+72(%rip)\n    movq %r10, eq_cpu+80(%rip)\n    movq %r11, eq_cpu+88(%rip)\n"
        "    movq %r12, eq_cpu+96(%rip)\n    movq %r13, eq_cpu+104(%rip)\n    movq %r14, eq_cpu+112(%rip)\n    movq %r15, eq_cpu+120(%rip)\n"
        "    movq eq_cpu+408(%rip), %rsp\n"
        "    pushfq\n    popq eq_cpu+384(%rip)\n    cld\n"
        "    movups %xmm0, eq_cpu+128(%rip)\n    movups %xmm1, eq_cpu+144(%rip)\n    movups %xmm2, eq_cpu+160(%rip)\n    movups %xmm3, eq_cpu+176(%rip)\n"
        "    movups %xmm4, eq_cpu+192(%rip)\n    movups %xmm5, eq_cpu+208(%rip)\n    movups %xmm6, eq_cpu+224(%rip)\n    movups %xmm7, eq_cpu+240(%rip)\n"
        "    movups %xmm8, eq_cpu+256(%rip)\n    movups %xmm9, eq_cpu+272(%rip)\n    movups %xmm10, eq_cpu+288(%rip)\n    movups %xmm11, eq_cpu+304(%rip)\n"
        "    movups %xmm12, eq_cpu+320(%rip)\n    movups %xmm13, eq_cpu+336(%rip)\n    movups %xmm14, eq_cpu+352(%rip)\n    movups %xmm15, eq_cpu+368(%rip)\n"
        "    popq %r15\n    popq %r14\n    popq %r13\n    popq %r12\n    popq %rbp\n    popq %rbx\n"
        "    retq\n"
        ".size eq_cpu_run, . - eq_cpu_run\n");

_Static_assert(offsetof(EqCpu, x) == 128u && offsetof(EqCpu, flags) == 384u && offsetof(EqCpu, code) == 392u && offsetof(EqCpu, stack) == 408u, "as eq_cpu_run has them");

// The wide registers, whose lower parts eq_cpu has as well.
typedef struct EqCpuWide EqCpuWide;
struct EqCpuWide
{
    uint64_t z[32][8];
    uint64_t k[8];
};

static EqCpuWide eq_cpu_wide __asm__("eq_cpu_wide") __attribute__((used, aligned(64)));

// Runs eq_cpu_run with these registers, too.
__attribute__((naked, noinline, target("avx512f,avx512bw")))
static void eq_cpu_run_wide(void)
{
    __asm__(".irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
            "    vmovdqu64 eq_cpu_wide+64*\\n(%rip), %zmm\\n\n"
            ".endr\n"
            ".irp n,0,1,2,3,4,5,6,7\n"
            "    kmovq eq_cpu_wide+2048+8*\\n(%rip), %k\\n\n"
            ".endr\n"
            "    callq eq_cpu_run\n"
            ".irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
            "    vmovdqu64 %zmm\\n, eq_cpu_wide+64*\\n(%rip)\n"
            ".endr\n"
            ".irp n,0,1,2,3,4,5,6,7\n"
            "    kmovq %k\\n, eq_cpu_wide+2048+8*\\n(%rip)\n"
            ".endr\n"
            "    vzeroupper\n"
            "    retq\n");
}

typedef struct EqCpuTest EqCpuTest;
struct EqCpuTest
{
    EqRun* run;
    uint32_t jobs; // processes that share the instructions of an object
    uint8_t* area;
    uint8_t* code;
    uint64_t* forms; // the hashes of those seen, or 0
    uint32_t form_count;
    uint32_t tested;
    uint32_t skipped; // eq_step says that it doesn't know the instruction with these operands
    uint32_t failed;
    uint32_t every;    // of eq_write_wide_forms' forms: one in so many is tested. 0 for other code
    uint32_t written;  // and how many there are
    uint32_t gaps[EQ_GAPS]; // of which so many can't be tested
};

static sigjmp_buf eq_cpu_trap;

static void eq_cpu_signal(int number)
{
    siglongjmp(eq_cpu_trap, number);
}

static uint64_t eq_cpu_random(uint64_t* state)
{
    static const uint64_t edges[] = { 0u, 1u, 2u, 0x7Fu, 0x80u, 0xFFu, 0x7FFFu, 0x8000u, 0xFFFFu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, UINT64_C(0x7FFFFFFFFFFFFFFF), UINT64_C(0x8000000000000000), UINT64_MAX, UINT64_C(0x3FF0000000000000), UINT64_C(0xC1E0000000000000), UINT64_C(0x41DFFFFFFFC00000), UINT64_C(0x7FF8000000000000), UINT64_C(0x7FF0000000000000), UINT64_C(0x3F8000004F000000), UINT64_C(0x43E0000000000000) };
    *state = eq_mix(*state, 91u);
    const uint64_t r = *state;
    const uint64_t near_one = (r & UINT64_C(0x800FFFFFFFFFFFFF)) | (uint64_t)(1016u + (r >> 53 & 31u)) << 52;
    const uint64_t floats = (r & UINT64_C(0x807FFFFF807FFFFF)) | (uint64_t)(120u + (r >> 53 & 31u)) << 55 | (uint64_t)(120u + (r >> 24 & 31u)) << 23;
    const uint32_t kind = (uint32_t)(eq_mix(r, 5u) >> 40) & 7u;
    return kind < 2u ? r : kind == 2u ? r & 0xFFu : kind == 3u ? near_one : kind == 4u ? floats : edges[(r >> 20) % (sizeof(edges) / sizeof(edges[0]))];
}

// The form of an instruction, or 0 if it can't be tested here.
static uint64_t eq_cpu_form(const EqInsn* in)
{
    uint64_t h = 14695981039346656037u;
    bool ok = in->op != EQ_X_UNKNOWN && in->op != EQ_X_J && in->op != EQ_X_JMP && in->op != EQ_X_CALL && in->op != EQ_X_RET && in->op != EQ_X_UD1 && in->op != EQ_X_UD2 && in->op != EQ_X_SYSCALL && in->op != EQ_X_CPUID && in->op != EQ_X_XGETBV && in->op != EQ_X_CMPXCHG16B && in->op != EQ_X_HLT && in->op != EQ_X_FENCE && in->op != EQ_X_STMXCSR && in->op != EQ_X_LDMXCSR && in->rel == 0u && !in->lock;
    for (const char* c = in->name; *c != '\0'; c += 1)
    {
        h = eq_mix(h, (uint8_t)*c);
    }
    for (uint32_t i = 0u; i < in->count; i += 1u)
    {
        const EqOperand* const o = &in->v[i];
        const bool memory = o->kind == 'm';
        const bool exchange = memory && (in->op == EQ_X_XCHG || in->op == EQ_X_XADD || in->op == EQ_X_CMPXCHG);
        const uint32_t size = o->value == 0 ? 0u : o->value == (int8_t)o->value ? 1u : o->value == (int32_t)o->value ? 2u : 3u;
        const EqOperand* const before = i != 0u ? &in->v[i - 1u] : NULL;
        const bool same = before != NULL && !memory && before->kind == o->kind && before->reg == o->reg;
        const bool inside = before != NULL && !memory && before->kind == 'm' && o->kind == 'r' && (before->base == o->reg || before->index == o->reg);
        const bool addressed = !memory || (o->base != BUSTER_EQ_RIP && !o->fs && (o->base < BUSTER_EQ_NO_REG || o->index < BUSTER_EQ_NO_REG));
        ok = ok && o->rel == 0u && !exchange && (addressed || in->op == EQ_X_LEA);
        ok = ok && !(memory && (o->base == BUSTER_EQ_RIP || o->fs));
        h = eq_mix(h, (uint64_t)(uint8_t)o->kind | (uint64_t)o->width << 8 | (uint64_t)size << 16 | (uint64_t)o->scale << 20 | (uint64_t)o->high << 24 | (uint64_t)same << 25 | (uint64_t)inside << 26 |
                      (uint64_t)(o->kind == 'r' && o->reg >= 8u) << 27 | (uint64_t)(memory && o->base < BUSTER_EQ_NO_REG) << 28 | (uint64_t)(memory && o->index < BUSTER_EQ_NO_REG) << 29 |
                      (uint64_t)(memory && o->base == EQ_RSP) << 30 | (uint64_t)(memory && o->base == o->index) << 31);
        // The number of a shift, a lane or a permutation matters bit by bit.
        h = o->kind == 'i' && in->op != EQ_X_MOV && o->value == (int8_t)o->value ? eq_mix(h, (uint64_t)o->value) : h;
    }
    h = eq_mix(h, (uint64_t)in->rep);
    EqWide w;
    if (in->op == EQ_X_WIDE && eq_read_wide(&w, in))
    {
        h = eq_mix(h, (uint64_t)(w.mask != 0u) | (uint64_t)w.zeroes << 1 | (uint64_t)w.times << 8 | (uint64_t)w.place_bytes << 16 | (uint64_t)w.place_scale << 24);
        for (uint32_t i = 0u; i < w.count; i += 1u)
        {
            const EqOperand* const o = &w.v[i];
            h = eq_mix(h, (uint64_t)(uint8_t)o->kind | (uint64_t)o->width << 8 | (uint64_t)(o->kind == 'i' ? o->value & 0xFF : 0) << 16);
        }
    }
    return ok ? h | 1u : 0u;
}

static uint32_t eq_cpu_flag_places(uint32_t i)
{
    static const uint8_t place[5] = { 0u, 2u, 6u, 7u, 11u }; // carry, parity, zero, sign, overflow
    return place[i];
}

// Whether an operation gives one of several numbers that aren't one, whose bits eq_step doesn't claim.
static bool eq_cpu_makes_nan(const EqInsn* in)
{
    return in->op == EQ_X_FADD || in->op == EQ_X_FSUB || in->op == EQ_X_FMUL || in->op == EQ_X_FDIV || in->op == EQ_X_FSQRT || in->op == EQ_X_CVT_F_F;
}

static bool eq_cpu_same(const EqInsn* in, bool vector, uint64_t a, uint64_t b)
{
    bool same = a == b;
    if (!same && vector && eq_cpu_makes_nan(in))
    {
        same = in->width == 32u ? eq_one_nan(32u, a & UINT32_MAX) == eq_one_nan(32u, b & UINT32_MAX) && eq_one_nan(32u, a >> 32) == eq_one_nan(32u, b >> 32) : eq_one_nan(64u, a) == eq_one_nan(64u, b);
    }
    return same;
}

// The value of T, which may have unknowns.
static uint64_t eq_cpu_value(const EqWorld* w, EqTerm t)
{
    return w->values[t];
}

static void eq_cpu_print(const char* what, uint32_t number, uint64_t before, uint64_t mine, uint64_t processor)
{
    if (mine != processor)
    {
        printf("    %s %u was %#llx: eq_step says %#llx, the processor %#llx\n", what, number, (unsigned long long)before, (unsigned long long)mine, (unsigned long long)processor);
    }
}

// Runs IN, whose bytes are at BYTES, on the processor and in eq_step with the registers and memory that RANDOM gives. Returns
// false if they differ. SKIPPED says that eq_step gave up or the processor trapped.
static bool eq_cpu_once(EqCpuTest* t, const EqInsn* in, const uint8_t* bytes, uint64_t random, bool unknown, bool* skipped)
{
    static EqWorld world;
    EqRun* const run = t->run;
    Eq* const q = &run->q;
    EqState* const s = &run->walk[1]->now;
    EqCpu before;
    static uint8_t old[BUSTER_EQ_CPU_WINDOW];
    const uint64_t middle = BUSTER_EQ_CPU_AREA + BUSTER_EQ_CPU_BYTES / 2u;
    uint8_t* const window = t->area + BUSTER_EQ_CPU_BYTES / 2u - BUSTER_EQ_CPU_WINDOW / 2u;
    const uint64_t start = middle - BUSTER_EQ_CPU_WINDOW / 2u;
    if (world.values == NULL)
    {
        eq_open_world(&world);
    }
    EqWide w = { 0 };
    static EqCpuWide old_wide;
    const bool wide = (in->op == EQ_X_WIDE && eq_read_wide(&w, in)) || (in->op != EQ_X_WIDE && in->name[0] == 'v');
    const bool whole = (wide && w.name.kind == EQ_V_MOVE && w.name.from != 0u) || w.sse; // of a vector's size
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        before.r[i] = eq_cpu_random(&random);
        before.x[i][0] = eq_cpu_random(&random);
        before.x[i][1] = eq_cpu_random(&random);
    }
    for (uint32_t i = 0u; i < BUSTER_EQ_CPU_WINDOW; i += 8u)
    {
        const uint64_t v = eq_cpu_random(&random);
        memcpy(old + i, &v, 8u);
    }
    for (uint32_t i = 0u; i < 32u && wide; i += 1u)
    {
        for (uint32_t k = 0u; k < 8u; k += 1u)
        {
            uint64_t v = i < 16u && k < 2u ? before.x[i][k] : eq_cpu_random(&random);
            // Places for a gather: a few lanes on from the operand's address.
            v = w.place_bytes == 0u || i != w.places ? v : w.name.from == 8u ? v >> 20 & 7u : v >> 20 & UINT64_C(0x700000007);
            old_wide.z[i][k] = v;
            if (i < 16u && k < 2u)
            {
                before.x[i][k] = v;
            }
        }
        old_wide.k[i & 7u] = eq_cpu_random(&random);
    }
    before.flags = 0x202u;
    for (uint32_t i = 0u; i < 5u; i += 1u)
    {
        before.flags |= (eq_cpu_random(&random) >> 7 & 1u) << eq_cpu_flag_places(i);
    }
    // Division: often one that fits.
    if ((in->op == EQ_X_DIV || in->op == EQ_X_IDIV) && (random & 3u) != 0u)
    {
        const uint64_t top = in->op == EQ_X_IDIV && (before.r[EQ_RAX] >> (in->width - 1u) & 1u) != 0u ? UINT64_MAX : 0u;
        before.r[EQ_RDX] = top;
        before.r[EQ_RAX] = in->width == 8u ? (before.r[EQ_RAX] & ~UINT64_C(0xFF00)) | (top & 0xFF00u) : before.r[EQ_RAX];
    }
    // Addresses lead into the window.
    const uint64_t to = whole ? middle : middle + ((random >> 9 & 63u) & (in->aligned ? 48u : 63u)) - 32u;
    for (uint32_t i = 0u; i < in->count; i += 1u)
    {
        const EqOperand* const o = &in->v[i];
        if (o->kind == 'm' && o->base < BUSTER_EQ_NO_REG && o->index < BUSTER_EQ_NO_REG && o->base != o->index)
        {
            before.r[o->index] = in->op == EQ_X_LEA ? before.r[o->index] : random >> 40 & 7u;
            before.r[o->base] = to - (uint64_t)o->value - (before.r[o->index] << o->scale);
        }
        else if (o->kind == 'm' && o->base < BUSTER_EQ_NO_REG)
        {
            const uint64_t times = 1u + (o->index < BUSTER_EQ_NO_REG ? UINT64_C(1) << o->scale : 0u);
            before.r[o->base] = (to - (uint64_t)o->value) / times;
        }
        else if (o->kind == 'm' && o->index < BUSTER_EQ_NO_REG)
        {
            before.r[o->index] = (to - (uint64_t)o->value) >> o->scale;
        }
    }
    if (in->op == EQ_X_MOVS || in->op == EQ_X_STOS)
    {
        before.r[EQ_RDI] = to;
        before.r[EQ_RSI] = middle + 100u + (random >> 23 & 63u); // no overlap, as eq_step_string says
        before.r[EQ_RCX] = in->rep ? random >> 50 & 7u : before.r[EQ_RCX];
    }
    before.r[EQ_RSP] = in->op == EQ_X_PUSH || in->op == EQ_X_POP ? to : before.r[EQ_RSP];
    before.r[EQ_RBP] = in->op == EQ_X_LEAVE ? to : before.r[EQ_RBP];
    // The processor.
    memcpy(window, old, BUSTER_EQ_CPU_WINDOW);
    memcpy(t->code, bytes, in->size);
    memcpy(t->code + in->size, "\xff\x25\x00\x00\x00\x00", 6u); // jmpq *(%rip)
    const uint64_t back = (uint64_t)(uintptr_t)eq_cpu_back;
    memcpy(t->code + in->size + 6u, &back, sizeof(back));
    memcpy(&eq_cpu, &before, offsetof(EqCpu, code));
    eq_cpu.code = (uint64_t)(uintptr_t)t->code;
    eq_cpu_wide = old_wide;
    const int trapped = sigsetjmp(eq_cpu_trap, 1);
    if (trapped == 0 && wide)
    {
        eq_cpu_run_wide();
    }
    else if (trapped == 0)
    {
        eq_cpu_run();
    }
    // eq_step.
    eq_reset(q, UINT32_C(1) << (run->pair ? 16u : 20u), UINT64_C(4000000)); // a kernel's order makes flags of sums large, which are left out then
    eq_clear_world(&world, random, 0u);
    eq_clear_state(s);
    run->thing_count = 0u;
    s->side = 1u;
    s->memory = eq_memory(q, 0u);
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        s->r[i] = unknown ? eq_word(q, 64u, EQ_W_TEST, i, 0u, 0u) : eq_const(q, before.r[i], 64u);
        s->x[i][0] = unknown ? eq_word(q, 64u, EQ_W_TEST, 16u + 2u * i, 0u, 0u) : eq_const(q, before.x[i][0], 64u);
        s->x[i][1] = unknown ? eq_word(q, 64u, EQ_W_TEST, 17u + 2u * i, 0u, 0u) : eq_const(q, before.x[i][1], 64u);
        if (unknown)
        {
            eq_give(&world, s->r[i], UINT64_MAX, before.r[i]);
            eq_give(&world, s->x[i][0], UINT64_MAX, before.x[i][0]);
            eq_give(&world, s->x[i][1], UINT64_MAX, before.x[i][1]);
        }
    }
    for (uint32_t i = 0u; i < 32u && wide; i += 1u)
    {
        for (uint32_t k = i < 16u ? 2u : 0u; k < 8u; k += 1u)
        {
            const EqTerm word = eq_word(q, 64u, EQ_W_TEST, 128u + 8u * i + k, 0u, 0u);
            s->x[i][k] = unknown ? word : eq_const(q, old_wide.z[i][k], 64u);
            eq_give(&world, word, UINT64_MAX, old_wide.z[i][k]);
        }
        const EqTerm mask = eq_word(q, 64u, EQ_W_TEST, 512u + (i & 7u), 0u, 0u);
        s->k[i & 7u] = unknown ? mask : eq_const(q, old_wide.k[i & 7u], 64u);
        eq_give(&world, mask, UINT64_MAX, old_wide.k[i & 7u]);
    }
    EqBit flags[5];
    for (uint32_t i = 0u; i < 5u; i += 1u)
    {
        const uint32_t v = (uint32_t)(before.flags >> eq_cpu_flag_places(i)) & 1u;
        const EqTerm word = eq_word(q, 1u, EQ_W_TEST, 64u + i, 0u, 0u);
        flags[i] = unknown ? eq_bits(q, word)[0] : v;
        eq_give(&world, word, 1u, v);
    }
    eq_set_bits(s, EQ_F_ALL, flags);
    // All of the window's bytes, as stores or as what memory has at first.
    for (uint32_t i = 0u; i < BUSTER_EQ_CPU_WINDOW; i += 1u)
    {
        eq_fill_byte(&world, eq_byte_place(&world, 0u, start + i), 0u, start + i, old[i]);
        if (!unknown && i % 8u == 0u)
        {
            uint64_t v;
            memcpy(&v, old + i, 8u);
            s->memory = eq_store(q, s->memory, eq_const(q, start + i, 64u), eq_const(q, v, 64u));
        }
    }
    eq_step(run, s, in);
    bool same = true;
    *skipped = trapped != 0 || s->undecided != NULL || q->stop != EQ_GO_ON;
    if (!*skipped)
    {
        EqBit after[5];
        EqTerm memory[BUSTER_EQ_CPU_WINDOW / 8u];
        for (uint32_t i = 0u; i < BUSTER_EQ_CPU_WINDOW / 8u; i += 1u)
        {
            memory[i] = eq_load(q, s->memory, eq_const(q, start + 8u * i, 64u), 8u);
        }
        for (uint32_t i = 0u; i < 5u; i += 1u)
        {
            const char* const none = s->undecided;
            after[i] = eq_flag(run, s, 1u << i);
            // Not defined, or too big. The latter only with a kernel's order, where the parts of a sum may lie far apart.
            after[i] = s->undecided != none || q->stop != EQ_GO_ON ? UINT32_MAX : after[i];
            s->undecided = none;
        }
        eq_value_terms(q, &world);
        for (uint32_t i = 0u; i < 16u; i += 1u)
        {
            same = same && eq_cpu_same(in, false, eq_cpu_value(&world, s->r[i]), eq_cpu.r[i]);
            same = same && eq_cpu_same(in, true, eq_cpu_value(&world, s->x[i][0]), eq_cpu.x[i][0]) && eq_cpu_same(in, true, eq_cpu_value(&world, s->x[i][1]), eq_cpu.x[i][1]);
        }
        for (uint32_t i = 0u; i < 32u && wide; i += 1u)
        {
            for (uint32_t k = 0u; k < 8u; k += 1u)
            {
                same = same && eq_cpu_same(in, k < 2u, eq_cpu_value(&world, s->x[i][k]), eq_cpu_wide.z[i][k]);
            }
            same = same && eq_cpu_value(&world, s->k[i & 7u]) == eq_cpu_wide.k[i & 7u];
        }
        for (uint32_t i = 0u; i < 5u; i += 1u)
        {
            same = same && (after[i] == UINT32_MAX || eq_bit_value(q, &world, after[i]) == (eq_cpu.flags >> eq_cpu_flag_places(i) & 1u));
        }
        for (uint32_t i = 0u; i < BUSTER_EQ_CPU_WINDOW / 8u; i += 1u)
        {
            uint64_t v;
            memcpy(&v, window + 8u * i, 8u);
            same = same && eq_cpu_value(&world, memory[i]) == v;
        }
        if (!same)
        {
            for (uint32_t i = 0u; i < 16u; i += 1u)
            {
                eq_cpu_print("register", i, before.r[i], eq_cpu_value(&world, s->r[i]), eq_cpu.r[i]);
                eq_cpu_print("lower half of vector register", i, before.x[i][0], eq_cpu_value(&world, s->x[i][0]), eq_cpu.x[i][0]);
                eq_cpu_print("upper half of vector register", i, before.x[i][1], eq_cpu_value(&world, s->x[i][1]), eq_cpu.x[i][1]);
            }
            for (uint32_t i = 0u; i < 32u && wide; i += 1u)
            {
                for (uint32_t k = 0u; k < 8u; k += 1u)
                {
                    eq_cpu_print("8 bytes of a wide register, 8 times its number and", 8u * i + k, old_wide.z[i][k], eq_cpu_value(&world, s->x[i][k]), eq_cpu_wide.z[i][k]);
                }
                if (i < 8u)
                {
                    eq_cpu_print("mask", i, old_wide.k[i], eq_cpu_value(&world, s->k[i]), eq_cpu_wide.k[i]);
                }
            }
            for (uint32_t i = 0u; i < 5u; i += 1u)
            {
                const uint64_t v = eq_cpu.flags >> eq_cpu_flag_places(i) & 1u;
                eq_cpu_print("flag", i, before.flags >> eq_cpu_flag_places(i) & 1u, after[i] == UINT32_MAX ? v : eq_bit_value(q, &world, after[i]), v);
            }
            for (uint32_t i = 0u; i < BUSTER_EQ_CPU_WINDOW / 8u; i += 1u)
            {
                uint64_t v[2];
                memcpy(&v[0], old + 8u * i, 8u);
                memcpy(&v[1], window + 8u * i, 8u);
                eq_cpu_print("8 bytes of memory at", 8u * i, v[0], eq_cpu_value(&world, memory[i]), v[1]);
            }
        }
    }
    return same;
}

static void eq_open_cpu_test(EqCpuTest* t, EqRun* run, uint32_t jobs)
{
    static uint8_t stack[65536];
    const stack_t alternate = { .ss_sp = stack, .ss_size = sizeof(stack) };
    struct sigaction action = { .sa_handler = eq_cpu_signal, .sa_flags = SA_ONSTACK | SA_NODEFER };
    memset(t, 0, sizeof(*t));
    t->run = run;
    t->jobs = jobs;
    t->area = (uint8_t*)mmap((void*)(uintptr_t)BUSTER_EQ_CPU_AREA, BUSTER_EQ_CPU_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    t->code = (uint8_t*)mmap(NULL, 4096u, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    t->forms = (uint64_t*)calloc(BUSTER_EQ_CPU_FORMS, sizeof(uint64_t));
    if (t->area == MAP_FAILED || t->code == MAP_FAILED || t->forms == NULL || sigaltstack(&alternate, NULL) != 0 || sigaction(SIGSEGV, &action, NULL) != 0 || sigaction(SIGFPE, &action, NULL) != 0 || sigaction(SIGILL, &action, NULL) != 0 || sigaction(SIGBUS, &action, NULL) != 0)
    {
        fprintf(stderr, "wf_equiv: can't set up the processor's test\n");
        exit(2);
    }
}

// Whether ADDR is in a jump table, whose bytes the listing has as no-ops.
static bool eq_is_in_table(const EqObject* ob, uint64_t addr)
{
    const WfObjTable* const tables = (const WfObjTable*)ob->o.tables.data;
    bool found = false;
    for (uint32_t i = 0u; i < ob->o.tables.count && !found; i += 1u)
    {
        found = addr - tables[i].start < 4u * (uint64_t)tables[i].entries;
    }
    return found;
}

static void eq_cpu_print_insn(const EqObject* ob, const EqInsn* in)
{
    const WfObjInsn* const from = &((const WfObjInsn*)ob->o.insns.data)[wf_obj_insn_at(&ob->o, in->addr)];
    printf("wf_equiv: %s %s", from->mnemonic, from->operands);
}

// The slot of FORMS that has FORM, or the free one where it belongs.
static uint32_t eq_cpu_form_slot(const uint64_t* forms, uint64_t form)
{
    uint32_t at = (uint32_t)(form >> 20) & (BUSTER_EQ_CPU_FORMS - 1u);
    while (forms[at] != 0u && forms[at] != form)
    {
        at = (at + 1u) & (BUSTER_EQ_CPU_FORMS - 1u);
    }
    return at;
}

// Counts the forms of OB, which are eq_write_wide_forms', and those of them that eq_step_wide leaves out.
static void eq_cpu_count_gaps(EqCpuTest* t, const EqObject* ob)
{
    uint64_t* const forms = (uint64_t*)calloc(BUSTER_EQ_CPU_FORMS, sizeof(uint64_t));
    for (uint32_t i = 0u; i < ob->insn_count && forms != NULL && t->written < BUSTER_EQ_CPU_FORMS / 2u; i += 1u)
    {
        EqWide w;
        const EqInsn* const in = &ob->insns[i];
        const uint64_t form = eq_cpu_form(in);
        const uint32_t at = eq_cpu_form_slot(forms, form);
        const bool fresh = form != 0u && forms[at] == 0u;
        const uint32_t gap = fresh && in->op == EQ_X_WIDE && eq_read_wide(&w, in) ? eq_wide_gap(&w) : EQ_GAPS;
        forms[at] = fresh ? form : forms[at];
        t->written += fresh ? 1u : 0u;
        if (gap < EQ_GAPS)
        {
            t->gaps[gap] += 1u;
        }
    }
    free(forms);
    for (uint32_t i = 0u; i < EQ_GAPS; i += 1u)
    {
        if (t->gaps[i] != eq_wide_gaps[i].forms)
        {
            printf("wf_equiv: %u %s aren't tested, and eq_wide_gaps has %u\n", t->gaps[i], eq_wide_gaps[i].what, eq_wide_gaps[i].forms);
            t->failed += 1u;
        }
    }
}

// What testing an instruction found.
#define BUSTER_EQ_CPU_TESTED 1u
#define BUSTER_EQ_CPU_SKIPPED 2u
#define BUSTER_EQ_CPU_WRONG 4u    // the tool says something else than the processor
#define BUSTER_EQ_CPU_UNLISTED 8u // it can't be tested, and eq_wide_gaps doesn't say so

// Whether what was found is a fault. An instruction that no process got to the end of has nothing, or neither of the first two.
static bool eq_cpu_is_wrong(uint32_t found)
{
    return (found & (BUSTER_EQ_CPU_TESTED | BUSTER_EQ_CPU_SKIPPED)) == 0u || (found & (BUSTER_EQ_CPU_WRONG | BUSTER_EQ_CPU_UNLISTED)) != 0u;
}

// The instructions of an object that are tested, by their numbers, with what was found for each.
typedef struct EqCpuWork EqCpuWork;
struct EqCpuWork
{
    EqCpuTest* t;
    const EqObject* ob;
    const uint32_t* insns;
    uint8_t* found;
};

// Tests an instruction with a number of inputs that depend on its form alone, so it doesn't matter which process does.
static void eq_work_cpu(void* of, uint32_t number)
{
    const EqCpuWork* const w = (const EqCpuWork*)of;
    EqCpuTest* const t = w->t;
    const EqObject* const ob = w->ob;
    const EqInsn* const in = &ob->insns[w->insns[number]];
    const uint64_t form = eq_cpu_form(in);
    const uint8_t* const bytes = eq_section_data(ob, ob->o.text_section, in->addr, in->size);
    uint32_t runs = 0u;
    bool same = true;
    for (uint32_t k = 0u; k < (in->op == EQ_X_WIDE ? BUSTER_EQ_CPU_WIDE_RUNS : BUSTER_EQ_CPU_RUNS) && same; k += 1u)
    {
        bool skipped = false;
        t->run->pair = (k & 2u) != 0u; // what kernels need is written in other ways
        t->run->q.lanes = t->run->pair;
        same = eq_cpu_once(t, in, bytes, eq_mix(form, k), (k & 1u) != 0u, &skipped);
        runs += skipped ? 0u : 1u;
        if (!same)
        {
            eq_cpu_print_insn(ob, in);
            printf(", run %u with %s\n", k, (k & 1u) != 0u ? "unknowns" : "constants");
        }
    }
    t->run->pair = false;
    t->run->q.lanes = false;
    EqWide wide;
    const bool listed = in->op == EQ_X_WIDE && eq_read_wide(&wide, in) && eq_wide_gap(&wide) < EQ_GAPS;
    const bool unlisted = runs == 0u && t->every != 0u && !listed;
    if (unlisted || (runs == 0u && t->run->explain))
    {
        eq_cpu_print_insn(ob, in);
        printf(" isn't tested%s\n", unlisted ? ", and eq_wide_gaps doesn't say why" : "");
    }
    w->found[number] = (uint8_t)((runs != 0u ? BUSTER_EQ_CPU_TESTED : BUSTER_EQ_CPU_SKIPPED) | (same ? 0u : BUSTER_EQ_CPU_WRONG) | (unlisted ? BUSTER_EQ_CPU_UNLISTED : 0u));
}

// Tests each instruction of OB whose form is new, in several processes.
static void eq_cpu_test_object(EqCpuTest* t, const EqObject* ob)
{
    uint32_t* const insns = (uint32_t*)malloc(((size_t)ob->insn_count + 1u) * sizeof(uint32_t));
    uint32_t count = 0u;
    if (insns == NULL)
    {
        fprintf(stderr, "wf_equiv: out of memory\n");
        exit(2);
    }
    t->run->object[0] = ob;
    t->run->object[1] = ob;
    for (uint32_t i = 0u; i < ob->insn_count; i += 1u)
    {
        const EqInsn* const in = &ob->insns[i];
        const uint64_t form = eq_cpu_form(in);
        const uint32_t at = eq_cpu_form_slot(t->forms, form);
        const bool wanted = t->every == 0u || i % t->every == 0u;
        const bool fresh = wanted && form != 0u && t->forms[at] == 0u && t->form_count < BUSTER_EQ_CPU_FORMS / 2u && !eq_is_in_table(ob, in->addr);
        if (fresh && eq_section_data(ob, ob->o.text_section, in->addr, in->size) != NULL)
        {
            t->forms[at] = form;
            t->form_count += 1u;
            insns[count] = i;
            count += 1u;
        }
    }
    EqShared* const shared = (EqShared*)eq_share(sizeof(EqShared));
    EqCpuWork w = { .t = t, .ob = ob, .insns = insns, .found = (uint8_t*)eq_share((size_t)count + 1u) };
    if (!eq_in_processes(t->jobs, count, shared, eq_work_cpu, &w))
    {
        printf("wf_equiv: a process of the processor's test failed\n");
        t->failed += 1u;
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const uint32_t found = w.found[i];
        t->tested += (found & BUSTER_EQ_CPU_TESTED) != 0u ? 1u : 0u;
        t->skipped += (found & BUSTER_EQ_CPU_SKIPPED) != 0u ? 1u : 0u;
        if (found == 0u)
        {
            eq_cpu_print_insn(ob, &ob->insns[insns[i]]);
            printf(": no process got to the end of its test\n");
        }
        t->failed += eq_cpu_is_wrong(found) ? 1u : 0u;
    }
    free(insns);
}

static void eq_cpu_name(char out[64])
{
    uint32_t v[4] = { 0u };
    memset(out, 0, 64u);
    for (uint32_t i = 0u; i < 3u && __get_cpuid_max(0x80000000u, NULL) >= 0x80000004u; i += 1u)
    {
        __cpuid(0x80000002u + i, v[0], v[1], v[2], v[3]);
        memcpy(out + 16u * i, v, sizeof(v));
    }
}
