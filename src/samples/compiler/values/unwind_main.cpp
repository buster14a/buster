// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C++ half of the #5615 fixture: throw through each ordinary C frame, catch on the other side, and make sure
// backtrace() walks the wavefront frames under deep's tail of calls.
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <execinfo.h>
#include <stdexcept>
#include <ucontext.h>
#include <unwind.h>

typedef struct UnwindBig UnwindBig;
struct UnwindBig
{
    long v[6];
};

extern "C"
{
int uw_middle(int (*cb)(int), int v);
int uw_deep(int (*cb)(int), int n);
long uw_five(long (*cb)(long), long a, long b, long c, long d, long e, long f);
int uw_static_entry(int (*cb)(int), int v);
int uw_alias(int (*cb)(int), int v);
int uw_variadic(int (*cb)(int), int count, ...);
UnwindBig uw_big(long (*cb)(long), long v);
long uw_aligned(long (*cb)(long), long a, long b, long c, long d, long e, long g);
long uw_cpuid_nosave(void);
long uw_cpuid_saved(long leaf, long a, long b, long c);
void uw_cx16_setup(long cell_lo, long cell_hi, long exp_lo, long exp_hi);
long uw_cx16_read_cell_lo(void);
long uw_cx16_read_exp_lo(void);
long uw_cx16_nosave(void);
long uw_cx16_saved(long cell_lo, long exp_lo, long des_lo, long extra);
long uw_aligned_step(long a, long b, long c, long d, long e, long f, long g);
long uw_multi_ret(long x, long y);
}

static int failures;

static void note(bool ok)
{
    if (!ok)
    {
        failures += 1;
    }
}

static constexpr uint64_t STEP_RBX = 0x1111222233334444ULL;
static constexpr uint64_t STEP_R12 = 0x2222333344445555ULL;
static constexpr uint64_t STEP_R13 = 0x3333444455556666ULL;
static constexpr uint64_t STEP_R14 = 0x4444555566667777ULL;
static constexpr uint64_t STEP_R15 = 0x5555666677778888ULL;
static constexpr uint64_t STEP_RBP = 0x6666777788889999ULL;

struct StepCall
{
    void* fn;            // offset 0
    uint64_t a[7];       // offsets 8..56
    uint64_t ret_val;    // offset 64
    uint64_t expect_cfa; // offset 72
    uint64_t expect_ret; // offset 80
    uint64_t after[6];   // offsets 88..128 (rbx, rbp, r12, r13, r14, r15)
};

static StepCall* volatile g_step_active = nullptr;
static volatile uint32_t g_step_count = 0u;
static volatile uint32_t g_step_bad = 0u;
static volatile uint64_t g_step_bad_ip = 0u;
static volatile int g_step_bad_why = 0;

struct StepProbe
{
    uint64_t target_ip;
    uint64_t expect_cfa;
    uint64_t expect_ret;
    int stage;
    bool ok;
    int why;
};

static _Unwind_Reason_Code step_unwind_cb(struct _Unwind_Context* ctx, void* arg)
{
    StepProbe* p = static_cast<StepProbe*>(arg);
    const uint64_t ip = static_cast<uint64_t>(_Unwind_GetIP(ctx));
    if (p->stage == 0)
    {
        if (ip == p->target_ip)
        {
            p->stage = 1;
        }
        return _URC_NO_REASON;
    }
    if (static_cast<uint64_t>(_Unwind_GetCFA(ctx)) != p->expect_cfa)
    {
        p->why = 1;
    }
    else if (ip != p->expect_ret)
    {
        p->why = 2;
    }
    else if (static_cast<uint64_t>(_Unwind_GetGR(ctx, 3)) != STEP_RBX)
    {
        p->why = 3;
    }
    else if (static_cast<uint64_t>(_Unwind_GetGR(ctx, 6)) != STEP_RBP)
    {
        p->why = 4;
    }
    else if (static_cast<uint64_t>(_Unwind_GetGR(ctx, 12)) != STEP_R12)
    {
        p->why = 5;
    }
    else if (static_cast<uint64_t>(_Unwind_GetGR(ctx, 13)) != STEP_R13)
    {
        p->why = 6;
    }
    else if (static_cast<uint64_t>(_Unwind_GetGR(ctx, 14)) != STEP_R14)
    {
        p->why = 7;
    }
    else if (static_cast<uint64_t>(_Unwind_GetGR(ctx, 15)) != STEP_R15)
    {
        p->why = 8;
    }
    else
    {
        p->ok = true;
    }
    return _URC_END_OF_STACK;
}

static void step_sigtrap(int sig, siginfo_t* si, void* uctx)
{
    (void)sig;
    (void)si;
    ucontext_t* uc = static_cast<ucontext_t*>(uctx);
    StepCall* sc = g_step_active;
    const uint64_t ip = static_cast<uint64_t>(uc->uc_mcontext.gregs[REG_RIP]);
    if (sc == nullptr || ip == sc->expect_ret)
    {
        uc->uc_mcontext.gregs[REG_EFL] &= ~static_cast<greg_t>(0x100);
        return;
    }
    g_step_count += 1u;
    if (g_step_count > 10000u)
    {
        g_step_bad += 1u;
        g_step_bad_ip = ip;
        g_step_bad_why = 99;
        uc->uc_mcontext.gregs[REG_EFL] &= ~static_cast<greg_t>(0x100);
        return;
    }
    StepProbe probe = { ip, sc->expect_cfa, sc->expect_ret, 0, false, 0 };
    _Unwind_Backtrace(step_unwind_cb, &probe);
    if (!probe.ok)
    {
        g_step_bad += 1u;
        if (g_step_bad_ip == 0u)
        {
            g_step_bad_ip = ip;
            g_step_bad_why = probe.why != 0 ? probe.why : 10;
        }
    }
    uc->uc_mcontext.gregs[REG_EFL] |= static_cast<greg_t>(0x100);
}

__attribute__((noinline, naked)) static void step_trampoline(StepCall*)
{
    __asm__ __volatile__(
        "pushq %%rbp\n\t"
        "pushq %%rbx\n\t"
        "pushq %%r12\n\t"
        "pushq %%r13\n\t"
        "pushq %%r14\n\t"
        "pushq %%r15\n\t"
        "pushq %%rdi\n\t"
        "subq  $16, %%rsp\n\t"
        "movq  56(%%rdi), %%rax\n\t"
        "movq  %%rax, (%%rsp)\n\t"
        "movq  %%rsp, 72(%%rdi)\n\t"
        "leaq  1f(%%rip), %%rax\n\t"
        "movq  %%rax, 80(%%rdi)\n\t"
        "movq  0(%%rdi), %%r10\n\t"
        "movq  8(%%rdi), %%rax\n\t"
        "movq  16(%%rdi), %%rsi\n\t"
        "movq  24(%%rdi), %%rdx\n\t"
        "movq  32(%%rdi), %%rcx\n\t"
        "movq  40(%%rdi), %%r8\n\t"
        "movq  48(%%rdi), %%r9\n\t"
        "movq  %%rax, %%rdi\n\t"
        "movabsq $0x1111222233334444, %%rbx\n\t"
        "movabsq $0x6666777788889999, %%rbp\n\t"
        "movabsq $0x2222333344445555, %%r12\n\t"
        "movabsq $0x3333444455556666, %%r13\n\t"
        "movabsq $0x4444555566667777, %%r14\n\t"
        "movabsq $0x5555666677778888, %%r15\n\t"
        "pushfq\n\t"
        "orq   $0x100, (%%rsp)\n\t"
        "popfq\n\t"
        "call  *%%r10\n\t"
        "1:\n\t"
        "addq  $16, %%rsp\n\t"
        "popq  %%rdi\n\t"
        "movq  %%rax, 64(%%rdi)\n\t"
        "movq  %%rbx, 88(%%rdi)\n\t"
        "movq  %%rbp, 96(%%rdi)\n\t"
        "movq  %%r12, 104(%%rdi)\n\t"
        "movq  %%r13, 112(%%rdi)\n\t"
        "movq  %%r14, 120(%%rdi)\n\t"
        "movq  %%r15, 128(%%rdi)\n\t"
        "popq  %%r15\n\t"
        "popq  %%r14\n\t"
        "popq  %%r13\n\t"
        "popq  %%r12\n\t"
        "popq  %%rbx\n\t"
        "popq  %%rbp\n\t"
        "ret\n\t"
        :
        :
        : "memory");
}

static long run_stepped(const char* name, void* fn, uint32_t min_steps, long a0, long a1, long a2, long a3, long a4, long a5, long a6)
{
    StepCall sc = {};
    sc.fn = fn;
    sc.a[0] = static_cast<uint64_t>(a0);
    sc.a[1] = static_cast<uint64_t>(a1);
    sc.a[2] = static_cast<uint64_t>(a2);
    sc.a[3] = static_cast<uint64_t>(a3);
    sc.a[4] = static_cast<uint64_t>(a4);
    sc.a[5] = static_cast<uint64_t>(a5);
    sc.a[6] = static_cast<uint64_t>(a6);
    g_step_count = 0u;
    g_step_bad = 0u;
    g_step_bad_ip = 0u;
    g_step_bad_why = 0;
    g_step_active = &sc;
    step_trampoline(&sc);
    g_step_active = nullptr;
    const bool regs_ok = sc.after[0] == STEP_RBX && sc.after[1] == STEP_RBP && sc.after[2] == STEP_R12 &&
                         sc.after[3] == STEP_R13 && sc.after[4] == STEP_R14 && sc.after[5] == STEP_R15;
    if (g_step_bad != 0u || g_step_count < min_steps || !regs_ok)
    {
        std::printf("step FAIL %s: steps=%u bad=%u first_bad_ip=0x%llx why=%d regs_ok=%d\n", name, g_step_count, g_step_bad,
                    static_cast<unsigned long long>(g_step_bad_ip), g_step_bad_why, static_cast<int>(regs_ok));
        note(false);
    }
    return static_cast<long>(sc.ret_val);
}

__attribute__((noinline)) static int thrower(int v)
{
    if (v > 0)
    {
        throw std::runtime_error("boom");
    }
    return v;
}

__attribute__((noinline)) static int tracer(int v)
{
    (void)v;
    void* frames[64];
    return backtrace(frames, 64);
}

__attribute__((noinline)) static long identity_long(long v)
{
    return v;
}

__attribute__((noinline)) static long tracer_long(long v)
{
    (void)v;
    void* frames[64];
    return backtrace(frames, 64);
}

__attribute__((noinline)) static long thrower_long(long v)
{
    if (v >= 0)
    {
        throw std::runtime_error("five");
    }
    return v;
}

__attribute__((noinline)) static int thrower_static(int v)
{
    if (v > 0)
    {
        throw 9;
    }
    return v;
}

__attribute__((noinline)) static int thrower_alias(int v)
{
    if (v > 0)
    {
        throw 11;
    }
    return v;
}

__attribute__((noinline)) static int thrower_variadic(int v)
{
    if (v > 0)
    {
        throw 13;
    }
    return v;
}

__attribute__((noinline)) static long thrower_big(long v)
{
    if (v >= 0)
    {
        throw 7;
    }
    return v;
}

static void check_live(long a, long b, long c, long d, long e)
{
    note(a == 101 && b == 202 && c == 303 && d == 404 && e == 505);
}

int main(int argc, char** argv)
{
    const bool do_step = argc > 1 && std::strcmp(argv[1], "--step") == 0;
    {
        bool caught = false;
        try
        {
            uw_middle(thrower, 1);
        }
        catch (const std::exception& e)
        {
            caught = std::strcmp(e.what(), "boom") == 0;
        }
        note(caught);
    }
    {
        bool caught = false;
        try
        {
            uw_deep(thrower, 5);
        }
        catch (...)
        {
            caught = true;
        }
        note(caught);
    }
    {
        const long a = 101;
        const long b = a * 2;
        const long c = a * 3;
        const long d = a * 4;
        const long e = a * 5;
        bool caught = false;
        try
        {
            uw_five(thrower_long, 1, 2, 3, 4, 5, 6);
        }
        catch (const std::exception& ex)
        {
            caught = std::strcmp(ex.what(), "five") == 0;
        }
        note(caught);
        check_live(a, b, c, d, e);
    }
    {
        bool caught = false;
        try
        {
            uw_static_entry(thrower_static, 9);
        }
        catch (int value)
        {
            caught = value == 9;
        }
        note(caught);
    }
    {
        bool caught = false;
        try
        {
            uw_alias(thrower_alias, 1);
        }
        catch (int value)
        {
            caught = value == 11;
        }
        note(caught);
    }
    {
        bool caught = false;
        try
        {
            uw_variadic(thrower_variadic, 3, 1L, 2L, 3L);
        }
        catch (int value)
        {
            caught = value == 13;
        }
        note(caught);
    }
    {
        bool caught = false;
        UnwindBig out = {};
        try
        {
            out = uw_big(thrower_big, 5);
        }
        catch (int value)
        {
            caught = value == 7;
        }
        note(caught && out.v[0] == 0);
    }
    {
        const int frames = uw_deep(tracer, 5) - 5 - 3;
        note(frames >= 8);
    }
    {
        // 2*3 + 4*5 + 6*7 + 8*11 + 10*13 + 7 (g) is 293; the callback adds buf[3] (7) and the address modulo 64 (0).
        note(uw_aligned(identity_long, 1, 2, 3, 4, 5, 7) == 300);
        const long a = 101;
        const long b = a * 2;
        const long c = a * 3;
        const long d = a * 4;
        const long e = a * 5;
        bool caught = false;
        try
        {
            uw_aligned(thrower_long, 1, 2, 3, 4, 5, 7);
        }
        catch (const std::exception& ex)
        {
            caught = std::strcmp(ex.what(), "five") == 0;
        }
        note(caught);
        check_live(a, b, c, d, e);
        note(uw_aligned(tracer_long, 1, 2, 3, 4, 5, 7) - 293 >= 4);
    }
    {
        // Direct value checks of the M5 targets (compared identically against clang).
        const long c0 = uw_cpuid_nosave();
        note(uw_cpuid_saved(0, 10, 20, 30) == c0 + 10 * 3 + 20 * 5 + 30 * 7);
        uw_cx16_setup(42, 0, 42, 0);
        note(uw_cx16_nosave() == 1 && uw_cx16_read_cell_lo() == 77);
        uw_cx16_setup(42, 0, 99, 0);
        note(uw_cx16_nosave() == 0 && uw_cx16_read_cell_lo() == 42 && uw_cx16_read_exp_lo() == 42);
        note(uw_cx16_saved(10, 10, 50, 7) == 1000 + 50 + 10 + 7 * 11 + 50 * 3);
        note(uw_cx16_saved(10, 20, 50, 7) == 0 + 10 + 10 + 7 * 11 + 50 * 3);
        // g = 7 + 1*2 + 6*3 = 27; buf[0] = 27+2+3+4+5+0 = 41; buf[7] = 48; sum = 41 + 48 + 27 = 116.
        note(uw_aligned_step(1, 2, 3, 4, 5, 6, 7) == 116);
        note(uw_multi_ret(5, 2) == 17 && uw_multi_ret(-20, 2) == 22 && uw_multi_ret(-3, 2) == 0);
    }
    if (do_step)
    {
        // Single-step every instruction on the normal stack (no SA_ONSTACK): the kernel writes the SIGTRAP frame
        // strictly below rsp, immediately exposing any stale CFI rule that reads below rsp.
        struct sigaction sa = {};
        sa.sa_sigaction = step_sigtrap;
        sa.sa_flags = SA_SIGINFO;
        sigemptyset(&sa.sa_mask);
        note(sigaction(SIGTRAP, &sa, nullptr) == 0);

        const long c0 = run_stepped("uw_cpuid_nosave", reinterpret_cast<void*>(uw_cpuid_nosave), 10u, 0, 0, 0, 0, 0, 0, 0);
        note(run_stepped("uw_cpuid_saved", reinterpret_cast<void*>(uw_cpuid_saved), 10u, 0, 10, 20, 30, 0, 0, 0) == c0 + 340);

        uw_cx16_setup(42, 0, 42, 0);
        note(run_stepped("uw_cx16_nosave_eq", reinterpret_cast<void*>(uw_cx16_nosave), 10u, 0, 0, 0, 0, 0, 0, 0) == 1);
        note(uw_cx16_read_cell_lo() == 77);

        uw_cx16_setup(42, 0, 99, 0);
        note(run_stepped("uw_cx16_nosave_ne", reinterpret_cast<void*>(uw_cx16_nosave), 10u, 0, 0, 0, 0, 0, 0, 0) == 0);
        note(uw_cx16_read_cell_lo() == 42 && uw_cx16_read_exp_lo() == 42);

        note(run_stepped("uw_cx16_saved_eq", reinterpret_cast<void*>(uw_cx16_saved), 10u, 10, 10, 50, 7, 0, 0, 0) == 1287);
        note(run_stepped("uw_cx16_saved_ne", reinterpret_cast<void*>(uw_cx16_saved), 10u, 10, 20, 50, 7, 0, 0, 0) == 247);

        note(run_stepped("uw_aligned_step", reinterpret_cast<void*>(uw_aligned_step), 30u, 1, 2, 3, 4, 5, 6, 7) == 116);
        note(run_stepped("uw_multi_ret_pos", reinterpret_cast<void*>(uw_multi_ret), 5u, 5, 2, 0, 0, 0, 0, 0) == 17);
        note(run_stepped("uw_multi_ret_neg", reinterpret_cast<void*>(uw_multi_ret), 5u, -20, 2, 0, 0, 0, 0, 0) == 22);
        note(run_stepped("uw_multi_ret_mid", reinterpret_cast<void*>(uw_multi_ret), 5u, -3, 2, 0, 0, 0, 0, 0) == 0);
    }
    if (failures != 0)
    {
        std::printf("unwind failures %d\n", failures);
        return 1;
    }
    std::puts(do_step ? "unwind step ok" : "unwind ok");
    return 0;
}
