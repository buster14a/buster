// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs B2's machine operations and the IR they were selected from side by side (#5833, #5524 Opt-3.3b).
#pragma once

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <buster/compiler/opt/b2_soa.c>
#include <buster/compiler/opt/x86_64/b2_interp.c>
#include <buster/compiler/opt/b2_verify.c>

// ---------------------------------------------------------------------------
// 1. A module's machine code
// ---------------------------------------------------------------------------

typedef struct B2xCode B2xCode;
struct B2xCode
{
    WfOptIrArena arena;
    WfOptSoAModule soa;
    WfOptB2Work work;
    WfOptB2FuncOut* outs; // one a function, its arrays in ARENA
    bool soa_ok;
    bool work_ok;
};

static void* b2x_copy(WfOptIrArena* arena, const void* src, size_t count, size_t size, bool* ok)
{
    void* const dst = wf_opt_ir_arena_alloc(arena, count * size + 1u, 64u);
    *ok = *ok && dst != NULL;
    if (dst != NULL && src != NULL && count != 0u)
    {
        memcpy(dst, src, count * size);
    }
    return dst;
}

// Function FI through K-LiveDCE, K-Match and K-RA, with certificates; the kernels' workspace is theirs to reuse, so what
// the machine interpreter reads is copied. False when B2 gives up on the function.
static bool b2x_compile_func(B2xCode* code, const WfOptModule* mod, uint32_t fi, WfOptB2FuncOut* kept)
{
    const WfOptFunc* const fn = &mod->funcs[fi];
    WfOptB2FuncOut out;
    memset(&out, 0, sizeof(out));
    bool ok = wf_b2_soa_run_func(&code->work, &code->soa.funcs[fi], fi, WF_B2_K_ALL, true, &out);
    if (ok)
    {
        const uint32_t nb = fn->block_count;
        const uint32_t edges = out.edge_mop_count != 0u ? fn->succ_count : 0u;
        WfOptIrArena* const a = &code->arena;
        *kept = out;
        kept->live_bits = (uint64_t*)b2x_copy(a, out.live_bits, (out.val_count + 63u) / 64u, 8u, &ok);
        kept->alloca_off = out.alloca_off != NULL ? (uint32_t*)b2x_copy(a, out.alloca_off, fn->inst_count, 4u, &ok) : NULL;
        kept->vmops = (WfOptMop*)b2x_copy(a, out.vmops, out.vmop_count, sizeof(WfOptMop), &ok);
        kept->bb_pmop_off = (uint32_t*)b2x_copy(a, out.bb_pmop_off, nb, 4u, &ok);
        kept->bb_pmop_cnt = (uint32_t*)b2x_copy(a, out.bb_pmop_cnt, nb, 4u, &ok);
        kept->pmops = (WfOptPhysMop*)b2x_copy(a, out.pmops, out.pmop_count, sizeof(WfOptPhysMop), &ok);
        kept->pcerts = (WfOptPhysCert*)b2x_copy(a, out.pcerts, out.pmop_count, sizeof(WfOptPhysCert), &ok);
        kept->edge_mop_off = (uint32_t*)b2x_copy(a, out.edge_mop_off, edges, 4u, &ok);
        kept->edge_mop_cnt = (uint32_t*)b2x_copy(a, out.edge_mop_cnt, edges, 4u, &ok);
        kept->edge_mops = (WfOptPhysMop*)b2x_copy(a, out.edge_mops, out.edge_mop_count, sizeof(WfOptPhysMop), &ok);
        kept->edge_certs = (WfOptPhysCert*)b2x_copy(a, out.edge_certs, out.edge_mop_count, sizeof(WfOptPhysCert), &ok);
    }
    if (!ok)
    {
        memset(kept, 0, sizeof(*kept));
    }
    return ok;
}

// Every function of MOD. One B2 gives up on has no operations, and makes the result false.
static bool b2x_compile(B2xCode* code, const WfOptModule* mod)
{
    memset(code, 0, sizeof(*code));
    const size_t cap = UINT64_C(512) << 20;
    code->soa_ok = wf_b2_soa_build_from_mod(mod, &code->soa, cap);
    code->work_ok = code->soa_ok && wf_b2_work_init(&code->work, cap);
    code->work.syms = mod->syms;
    bool ok = code->work_ok && wf_opt_ir_arena_init(&code->arena, cap);
    code->outs = ok ? (WfOptB2FuncOut*)wf_opt_ir_arena_zalloc(&code->arena, ((size_t)mod->func_count + 1u) * sizeof(WfOptB2FuncOut), 64u) : NULL;
    ok = ok && code->outs != NULL;
    for (uint32_t fi = 0u; fi < mod->func_count && code->outs != NULL; fi += 1u)
    {
        ok = b2x_compile_func(code, mod, fi, &code->outs[fi]) && ok;
    }
    return ok;
}

static void b2x_free(B2xCode* code)
{
    if (code->work_ok)
    {
        wf_b2_work_destroy(&code->work);
    }
    if (code->soa_ok)
    {
        wf_b2_soa_destroy(&code->soa);
    }
    wf_opt_ir_arena_destroy(&code->arena);
    memset(code, 0, sizeof(*code));
}

// ---------------------------------------------------------------------------
// 2. Two runs of one function
// ---------------------------------------------------------------------------

typedef struct B2xPair B2xPair;
struct B2xPair
{
    WfInterpState ir;
    WfOptInterpResult ir_res;
    WfB2iMachine machine;
    WfOptInterpResult machine_res;
    uint64_t ir_ns;
    uint64_t machine_ns;
    char why[512]; // what differed first
};

enum B2xVerdict
{
    B2X_MATCH,
    B2X_IR_STOPPED, // the IR interpreter refuses the program, so there is nothing to compare
    B2X_REFUSED,    // the machine interpreter has no meaning for an operation or a type
    B2X_MISMATCH,
    B2X_GIVEN_UP,   // B2 has no output for the function
    B2X_VERDICTS,
};

static uint64_t b2x_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

// Both have the module's globals from address FIRST on. STEPS limits each run of either: a wrong branch may never end.
static void b2x_open(B2xPair* p, const WfOptModule* mod, const B2xCode* code, uint64_t first, uint64_t steps)
{
    memset(p, 0, sizeof(*p));
    wf_interp_open(&p->ir, mod, first, steps, &p->ir_res);
    wf_b2i_open(&p->machine, mod, code->outs, first, steps, &p->machine_res);
}

static void b2x_close(B2xPair* p)
{
    wf_interp_close(&p->ir);
    wf_b2i_close(&p->machine);
    wf_opt_interp_result_destroy(&p->ir_res);
    wf_opt_interp_result_destroy(&p->machine_res);
}

// Whether every byte that the IR's memory defines is defined and the same in the machine's. Both runs allocate in the
// same order, so objects are compared by index; a frame's allocas stay in the table after the return.
static bool b2x_same_memory(B2xPair* p)
{
    const WfInterpState* const a = &p->ir;
    const WfInterpState* const b = &p->machine.st;
    bool same = a->obj_count == b->obj_count;
    if (!same)
    {
        snprintf(p->why, sizeof(p->why), "%u objects in memory, the IR has %u", b->obj_count, a->obj_count);
    }
    for (uint32_t i = 0u; i < a->obj_count && same; i += 1u)
    {
        const WfInterpObj* const x = &a->objs[i];
        const WfInterpObj* const y = &b->objs[i];
        same = x->base == y->base && x->size == y->size && x->kind == y->kind && x->freed == y->freed;
        if (!same)
        {
            snprintf(p->why, sizeof(p->why), "object %u has another address, size or state than the IR's", i);
        }
        const size_t off = (size_t)(x->base - x->page_base);
        if (same && x->sh == NULL && y->sh == NULL)
        {
            same = memcmp(x->data + off, y->data + off, x->size) == 0;
        }
        for (uint32_t k = 0u; k < x->size && ((x->sh != NULL || y->sh != NULL) || !same); k += 1u)
        {
            const uint8_t undef = x->sh != NULL ? x->sh[off + k] : 0u;
            const uint8_t undef_y = y->sh != NULL ? y->sh[off + k] : 0u;
            if (((x->data[off + k] ^ y->data[off + k]) & (uint8_t)~undef) != 0u || (undef_y & (uint8_t)~undef) != 0u)
            {
                snprintf(p->why, sizeof(p->why), "memory: object %u (kind %u, size %u) byte %u is 0x%02x (undefined bits 0x%02x), the IR has 0x%02x (0x%02x)",
                         i, x->kind, x->size, k, y->data[off + k], undef_y, x->data[off + k], undef);
                same = false;
                break;
            }
        }
    }
    return same;
}

static bool b2x_same_trace(B2xPair* p)
{
    const WfOptInterpResult* const a = &p->ir_res;
    const WfOptInterpResult* const b = &p->machine_res;
    bool same = true;
    const uint32_t n = a->trace_count < b->trace_count ? a->trace_count : b->trace_count;
    for (uint32_t i = 0u; i < n && same; i += 1u)
    {
        const WfOptTraceEvent* const x = &a->trace[i];
        const WfOptTraceEvent* const y = &b->trace[i];
        same = x->kind == y->kind && x->mem_order == y->mem_order && x->size_or_subop == y->size_or_subop && x->sym_id == y->sym_id &&
               x->addr == y->addr && x->val0 == y->val0 && x->val1 == y->val1;
        if (!same)
        {
            snprintf(p->why, sizeof(p->why), "event %u: kind %u size %u addr 0x%llx values 0x%llx 0x%llx, the IR has kind %u size %u addr 0x%llx values 0x%llx 0x%llx",
                     i, y->kind, y->size_or_subop, (unsigned long long)y->addr, (unsigned long long)y->val0, (unsigned long long)y->val1,
                     x->kind, x->size_or_subop, (unsigned long long)x->addr, (unsigned long long)x->val0, (unsigned long long)x->val1);
        }
    }
    if (same && a->trace_count != b->trace_count)
    {
        snprintf(p->why, sizeof(p->why), "%u events, the IR has %u", b->trace_count, a->trace_count);
        same = false;
    }
    return same;
}

static bool b2x_same_value(const WfOptInterpResult* a, const WfOptInterpResult* b)
{
    return a->exited == b->exited && a->exit_code == b->exit_code && a->ret_u64 == b->ret_u64 && a->ret_hi64 == b->ret_hi64 &&
           memcmp(&a->ret_f64, &b->ret_f64, 8u) == 0 && memcmp(a->ret_vec, b->ret_vec, sizeof(a->ret_vec)) == 0;
}

// A result for a message, as HIGH:LOW where it has a high word.
static void b2x_value_text(char* text, size_t room, const WfOptInterpResult* r)
{
    if (r->ret_hi64 != 0u)
    {
        snprintf(text, room, "0x%llx:%016llx", (unsigned long long)r->ret_hi64, (unsigned long long)r->ret_u64);
    }
    else
    {
        snprintf(text, room, "0x%llx", (unsigned long long)r->ret_u64);
    }
}

static bool b2x_same_result(B2xPair* p)
{
    const WfOptInterpResult* const a = &p->ir_res;
    const WfOptInterpResult* const b = &p->machine_res;
    const bool same = b2x_same_value(a, b);
    if (!same)
    {
        char returned[40];
        char wanted[40];
        b2x_value_text(returned, sizeof(returned), b);
        b2x_value_text(wanted, sizeof(wanted), a);
        snprintf(p->why, sizeof(p->why), "returns %s (exit %d), the IR returns %s (exit %d)", returned, b->exit_code, wanted, a->exit_code);
    }
    const bool same_out = a->stdout_len == b->stdout_len && a->stderr_len == b->stderr_len &&
                          memcmp(a->stdout_buf, b->stdout_buf, a->stdout_len) == 0 && memcmp(a->stderr_buf, b->stderr_buf, a->stderr_len) == 0;
    if (same && !same_out)
    {
        snprintf(p->why, sizeof(p->why), "prints something else than the IR does");
    }
    return same && same_out;
}

// What the two runs' results say, once both are done.
static enum B2xVerdict b2x_judge(B2xPair* p)
{
    enum B2xVerdict v = B2X_MATCH;
    if (!p->ir_res.ok)
    {
        v = B2X_IR_STOPPED;
        snprintf(p->why, sizeof(p->why), "%s", p->ir_res.msg);
    }
    else if (!p->machine_res.ok)
    {
        v = p->machine_res.err == WF_B2I_ERR_REFUSED ? B2X_REFUSED : B2X_MISMATCH;
        snprintf(p->why, sizeof(p->why), "%s", p->machine_res.msg);
    }
    else if (!b2x_same_trace(p) || !b2x_same_result(p) || !b2x_same_memory(p))
    {
        v = B2X_MISMATCH;
    }
    return v;
}

// Runs function symbol ENTRY as machine operations and WANTED, ENTRY itself or one that must do the same, as IR, and compares
// the result, the output, the events and all memory.
static enum B2xVerdict b2x_run(B2xPair* p, uint32_t wanted, uint32_t entry, const WfInterpVal* args, uint32_t argc)
{
    const uint64_t t0 = b2x_now_ns();
    wf_interp_call(&p->ir, wanted, args, argc);
    const uint64_t t1 = b2x_now_ns();
    if (p->ir_res.ok)
    {
        wf_b2i_call(&p->machine, entry, args, argc);
    }
    p->ir_ns += t1 - t0;
    p->machine_ns += b2x_now_ns() - t1;
    return b2x_judge(p);
}

typedef struct B2xThread B2xThread;
struct B2xThread
{
    B2xPair* pair;
    const WfInterpVal* args;
    uint32_t entry;
    uint32_t argc;
};

static void* b2x_thread(void* arg)
{
    const B2xThread* const t = (const B2xThread*)arg;
    const uint64_t t0 = b2x_now_ns();
    wf_b2i_call(&t->pair->machine, t->entry, t->args, t->argc);
    t->pair->machine_ns += b2x_now_ns() - t0;
    return NULL;
}

// The same for a whole program, whose two runs take seconds: one beside the other, since they share only the module.
static enum B2xVerdict b2x_run_program(B2xPair* p, uint32_t entry, const WfInterpVal* args, uint32_t argc)
{
    enum B2xVerdict v = B2X_MISMATCH;
    pthread_t other;
    B2xThread t = { .pair = p, .args = args, .entry = entry, .argc = argc };
    if (pthread_create(&other, NULL, b2x_thread, &t) != 0)
    {
        v = b2x_run(p, entry, entry, args, argc);
    }
    else
    {
        const uint64_t t0 = b2x_now_ns();
        wf_interp_call(&p->ir, entry, args, argc);
        p->ir_ns += b2x_now_ns() - t0;
        pthread_join(other, NULL);
        v = b2x_judge(p);
    }
    return v;
}

// ---------------------------------------------------------------------------
// 3. Generated functions over boundary values
// ---------------------------------------------------------------------------

#include "b2_exec_cases.c"
#include "b2_exec_homes.c"

typedef struct B2xSuite B2xSuite;
struct B2xSuite
{
    WfOptModule mod;
    B2xCode code;
    B2xGen gen;
    B2xPair pair;             // one for all functions
    WfInterpState fresh;      // the module's memory before anything ran
    WfOptInterpResult fresh_res;
    WfOptIrArena scratch;     // the checker's
    uint32_t globals;
};

#define BUSTER_B2X_VALUE_CAP 48u
#define BUSTER_B2X_ARG_CAP 10u
#define BUSTER_B2X_RUN_CAP 1000u // a function's inputs, past which they are sampled
#define BUSTER_B2X_RANDOM_CAP 24u
#define BUSTER_B2X_BESIDE_CAP 6u
#define BUSTER_B2X_STEPS UINT64_C(200000)

// The values that parameter K, of type TY, of a function with inputs INPUTS takes.
static uint32_t b2x_values(const B2xSuite* s, uint32_t k, uint8_t ty, uint8_t inputs, WfInterpVal* out)
{
    static const uint64_t ints[] = {
        0u, 1u, 2u, 3u, 7u, 0x7Fu, 0x80u, 0xFFu, 0x7FFFu, 0x8000u, 0xFFFFu, 0x10000u, 0x12345678u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, 0x100000000u,
        UINT64_C(0x123456789ABCDEF0), UINT64_C(0x7FFFFFFFFFFFFFFF), UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000001), UINT64_C(0xFFFFFFFF80000000),
        UINT64_C(0xFFFFFFFFFFFFFF80), UINT64_C(0xFFFFFFFFFFFFFFFE), UINT64_MAX,
    };
    static const uint64_t small[] = { 0u, 1u, 2u, 4u, UINT64_MAX, UINT64_MAX - 1u, UINT64_MAX - 3u };
    static const double reals[] = {
        0.0, -0.0, 1.0, -1.0, 0.5, -1.5, 3.0, 100.0, 1e10, -1e10, 4294967296.0, 1e-40, 5e-324, 1.7976931348623157e308, INFINITY, -INFINITY, NAN,
    };
    // Around the ends of each integer type's range, and below 0 for the unsigned ones, whose truncation is 0.
    static const double lowest[8] = { -128.0, -32768.0, -2147483648.0, -9223372036854775808.0, 0.0, 0.0, 0.0, 0.0 };
    static const double highest[8] = { 127.0, 32767.0, 2147483520.0, 9223371487098961920.0, 255.0, 65535.0, 4294967040.0, 18446742974197923840.0 };
    static const double inside[] = { 0.0, -0.0, 0.5, -0.5, 0.99, 1.0, 1.5, 2.0, 63.75, 100.0 };
    // Where in @buf the address forms lead, whose bytes are values as well, so that a comparison with them can hold.
    static const uint8_t pointed[] = { 128u, 120u, 112u, 104u, 144u, 136u, 0u, 40u, 24u };
    static const uint8_t pointed_mid[] = { 0u, 1u, 2u, 4u, 28u, 30u };
    const bool beside = inputs == B2X_INDEX || inputs == B2X_MEMORY;
    const bool index = inputs == B2X_INDEX && k == 1u;
    const uint32_t bytes = wf_ir_type_bytes(ty);
    uint32_t n = 0u;
    memset(out, 0, BUSTER_B2X_VALUE_CAP * sizeof(*out));
    if (wf_ir_type_is_wide_vec(ty))
    {
        // Every byte is another one, those of the low half alone, those of the upper half alone, and all bits.
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            for (uint32_t at = i == 2u ? bytes / 2u : 0u; at < (i == 1u ? bytes / 2u : bytes); at += 1u)
            {
                out[i].v.bytes[at] = i == 3u ? 0xFFu : (uint8_t)(at * 3u + 1u + k * 71u);
            }
        }
        n = 4u;
    }
    const WfOptSymbol* const data = &s->mod.syms[wf_opt_mod_find_sym(&s->mod, "buf", 3u)];
    const WfOptSymbol* const mid = &s->mod.syms[wf_opt_mod_find_sym(&s->mod, "mid", 3u)];
    const uint64_t buf = s->pair.ir.sym_addr[data - s->mod.syms];
    if (wf_ir_type_is_wide_vec(ty))
    {
        // Above.
    }
    else if (ty == WF_IR_TY_PTR)
    {
        out[0].v.u64 = buf + 128u;
        out[1].v.u64 = buf + 120u;
        out[2].v.u64 = buf + 136u;
        n = 3u;
    }
    else if (wf_ir_type_is_fp(ty))
    {
        double xs[BUSTER_B2X_VALUE_CAP];
        if (inputs >= B2X_FIT_I8 && inputs <= B2X_FIT_U64)
        {
            const uint32_t to = (uint32_t)(inputs - B2X_FIT_I8);
            memcpy(xs, inside, sizeof(inside));
            n = BUSTER_B2X_COUNT(inside);
            xs[n] = lowest[to];
            xs[n + 1u] = highest[to];
            xs[n + 2u] = to < 4u ? lowest[to] / 3.0 : highest[to] / 3.0;
            n += 3u;
        }
        else
        {
            // NaN comes last. Which of two NaNs an operation returns is up to the operands' order, which C does not fix, so
            // a function that may meet others, in memory or of its own making, gets none.
            memcpy(xs, reals, sizeof(reals));
            n = BUSTER_B2X_COUNT(reals) - (inputs == B2X_RANDOM || inputs == B2X_LOOP || beside ? 1u : 0u);
        }
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            if (ty == WF_IR_TY_F32)
            {
                out[i].v.f32 = (float)xs[i];
            }
            else
            {
                out[i].v.f64 = xs[i];
            }
        }
    }
    else
    {
        const uint64_t* const from = index ? small : ints;
        const uint32_t count = index ? BUSTER_B2X_COUNT(small) : BUSTER_B2X_COUNT(ints);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const uint64_t v = wf_interp_mask_u64(ty, from[i]);
            bool seen = false;
            for (uint32_t j = 0u; j < n; j += 1u)
            {
                seen = seen || out[j].v.u64 == v;
            }
            if (!seen)
            {
                out[n].v.u64 = v;
                n += 1u;
            }
        }
    }
    if (beside && k != 0u && !index && ty != WF_IR_TY_I1 && !wf_ir_type_is_wide_vec(ty))
    {
        for (uint32_t i = 0u; i < BUSTER_B2X_COUNT(pointed) + BUSTER_B2X_COUNT(pointed_mid); i += 1u)
        {
            const bool in_buf = i < BUSTER_B2X_COUNT(pointed);
            const uint8_t* const from = s->mod.data_pool + (in_buf ? data->data_off + pointed[i] : mid->data_off + pointed_mid[i - BUSTER_B2X_COUNT(pointed)]);
            memcpy(&out[n].v, from, bytes);
            n += (ty == WF_IR_TY_F32 && out[n].v.f32 != out[n].v.f32) || (ty == WF_IR_TY_F64 && out[n].v.f64 != out[n].v.f64) ? 0u : 1u;
        }
    }
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        out[i].ty = ty;
    }
    return n;
}

// Whether C defines the function's operation on these arguments.
static bool b2x_defined(uint8_t inputs, const WfInterpVal* args, uint32_t argc)
{
    bool ok = true;
    if (inputs == B2X_DIVIDE)
    {
        const WfInterpVal* const a = &args[argc - 2u];
        const WfInterpVal* const b = &args[argc - 1u];
        const uint64_t least = UINT64_C(1) << (wf_ir_type_bits(a->ty) - 1u);
        ok = b->v.u64 != 0u && !(a->v.u64 == least && b->v.u64 == wf_interp_mask_u64(b->ty, UINT64_MAX));
    }
    else if (inputs == B2X_SHIFT)
    {
        // A count of an __int128 comes in an i64.
        ok = args[argc - 1u].v.u64 < (argc == 3u ? 128u : wf_ir_type_bits(args[argc - 1u].ty));
    }
    return ok;
}

// Appends the arguments to what differed.
static void b2x_add_args(B2xPair* p, const WfInterpVal* args, uint32_t argc)
{
    size_t used = strlen(p->why);
    for (uint32_t k = 0u; k < argc && used < sizeof(p->why); k += 1u)
    {
        const int n = snprintf(p->why + used, sizeof(p->why) - used, "%s0x%llx%s", k == 0u ? "; arguments " : " ", (unsigned long long)args[k].v.u64, k + 1u == argc ? "" : ",");
        used += n > 0 ? (size_t)n : 0u;
    }
}

static uint32_t b2x_symbol(const B2xSuite* s, const char* name)
{
    return wf_opt_mod_find_sym(&s->mod, name, (uint32_t)strlen(name));
}

// Makes ST ready for another run: no frame, no output, no events, and no objects but the module's.
static void b2x_reset(WfInterpState* st, uint32_t globals)
{
    while (st->obj_count > globals)
    {
        st->obj_count -= 1u;
        free(st->objs[st->obj_count].data);
        free(st->objs[st->obj_count].sh);
    }
    st->depth = 0u;
    st->val_used = 0u;
    st->arg_used = 0u;
    st->agg_used = 0u;
    st->res->ok = true;
    st->res->exited = false;
    st->res->err = 0u;
    st->res->trace_count = 0u;
    st->res->stdout_len = 0u;
    st->res->stderr_len = 0u;
}

static void b2x_reset_both(B2xSuite* s)
{
    B2xPair* const p = &s->pair;
    b2x_reset(&p->ir, s->globals);
    b2x_reset(&p->machine.st, s->globals);
    // A run that stopped early may have used fewer addresses than the other.
    p->machine.st.next_page_va = p->ir.next_page_va;
}

// Both states with the module's memory as it was before anything ran.
static void b2x_ready(B2xSuite* s)
{
    B2xPair* const p = &s->pair;
    b2x_reset_both(s);
    for (uint32_t i = 0u; i < s->globals; i += 1u)
    {
        const WfInterpObj* const from = &s->fresh.objs[i];
        WfInterpObj* const to[2] = { &p->ir.objs[i], &p->machine.st.objs[i] };
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            memcpy(to[k]->data, from->data, from->mapped_bytes);
            free(to[k]->sh);
            to[k]->sh = NULL;
        }
    }
}

// The inputs of a case, one after the other.
typedef struct B2xInput B2xInput;
struct B2xInput
{
    uint32_t sym; // the function's symbol
    uint32_t argc;
    uint32_t count;
    bool picked; // not every combination of the values, of which there are too many
    uint8_t inputs;
    uint64_t seed;
    uint32_t counts[BUSTER_B2X_ARG_CAP];
    WfInterpVal values[BUSTER_B2X_ARG_CAP][BUSTER_B2X_VALUE_CAP];
};

// Case C's inputs, CAP of them at most.
static void b2x_input_open(B2xInput* in, const B2xSuite* s, const B2xCase* c, uint32_t cap)
{
    in->sym = c->sym;
    const WfOptFunc* const fn = &s->mod.funcs[s->mod.syms[in->sym].func_idx];
    uint64_t all = 1u;
    for (uint32_t k = 0u; k < fn->param_count; k += 1u)
    {
        in->counts[k] = b2x_values(s, k, s->mod.param_tys[fn->param_off + k], c->inputs, in->values[k]);
        all = all * in->counts[k] < UINT32_MAX ? all * in->counts[k] : UINT32_MAX;
    }
    const bool few = c->inputs == B2X_RANDOM || c->inputs == B2X_LOOP || c->inputs == B2X_FEW;
    cap = few && cap > BUSTER_B2X_RANDOM_CAP ? BUSTER_B2X_RANDOM_CAP : cap;
    cap = c->most != 0u && cap > c->most ? c->most : cap;
    cap = c->beside != 0u && cap > BUSTER_B2X_BESIDE_CAP ? BUSTER_B2X_BESIDE_CAP : cap;
    in->argc = fn->param_count;
    in->count = all < cap ? (uint32_t)all : cap;
    in->picked = all > cap;
    in->inputs = c->inputs;
    in->seed = UINT64_C(0x9E3779B97F4A7C15);
}

// Input I, for I from 0 on. False when C doesn't define what the function does with it.
static bool b2x_input_next(B2xInput* in, uint32_t i, WfInterpVal* args)
{
    uint64_t digits = i;
    for (uint32_t k = 0u; k < in->argc; k += 1u)
    {
        // Every combination where they are few, else ones picked by a fixed generator.
        if (in->picked)
        {
            in->seed = in->seed * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
            digits = in->seed >> 33;
        }
        args[k] = in->values[k][digits % in->counts[k]];
        digits /= in->counts[k];
    }
    return b2x_defined(in->inputs, args, in->argc);
}

// Runs case C over its inputs, CAP of them at most, until one does not match; *RUNS counts them. A twin's operations must also
// do what the IR of its original does.
static enum B2xVerdict b2x_run_case(B2xSuite* s, const B2xCase* c, uint32_t cap, WfB2iShapes* shapes, uint64_t* runs)
{
    B2xPair* const p = &s->pair;
    B2xInput in;
    b2x_input_open(&in, s, c, cap);
    const uint32_t original = c->of != 0u ? s->gen.cases[c->of - 1u].sym : in.sym;
    enum B2xVerdict v = s->code.outs[s->mod.syms[in.sym].func_idx].pmops == NULL ? B2X_GIVEN_UP : B2X_MATCH;
    p->why[0] = '\0';
    b2x_ready(s);
    p->machine.shapes = shapes;
    for (uint32_t i = 0u; i < in.count && v == B2X_MATCH; i += 1u)
    {
        WfInterpVal args[BUSTER_B2X_ARG_CAP];
        if (b2x_input_next(&in, i, args))
        {
            v = b2x_run(p, in.sym, in.sym, args, in.argc);
            *runs += 1u;
            if (v == B2X_MATCH && original != in.sym)
            {
                b2x_reset_both(s);
                v = b2x_run(p, original, in.sym, args, in.argc);
                *runs += 1u;
            }
            if (v == B2X_MATCH)
            {
                b2x_reset_both(s);
            }
            else
            {
                b2x_add_args(p, args, in.argc);
            }
        }
    }
    return v;
}

static const char* const b2x_verdict_names[B2X_VERDICTS] = {
    [B2X_MATCH] = "matches",
    [B2X_IR_STOPPED] = "is refused by the IR interpreter",
    [B2X_REFUSED] = "has an operation without a meaning",
    [B2X_MISMATCH] = "differs",
    [B2X_GIVEN_UP] = "is not compiled",
};

// Marks what FROM reaches in FN without entering AVOID, forward or against the edges.
static void b2x_reach(const WfOptFunc* fn, uint32_t from, uint32_t avoid, bool backward, uint8_t* seen, uint32_t* stack)
{
    uint32_t top = 0u;
    if (from != avoid && seen[from] == 0u)
    {
        seen[from] = 1u;
        stack[top] = from;
        top += 1u;
    }
    while (top != 0u)
    {
        top -= 1u;
        const WfOptBlock* const blk = &fn->blocks[stack[top]];
        const uint32_t* const next = backward ? fn->preds + blk->pred_off : fn->succs + blk->succ_off;
        const uint32_t count = backward ? blk->pred_count : blk->succ_count;
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            const uint32_t b = next[k];
            if (b < fn->block_count && b != avoid && seen[b] == 0u)
            {
                seen[b] = 1u;
                stack[top] = b;
                top += 1u;
            }
        }
    }
}

// Whether the blocks of each loop are next to each other in B2's order, its header first (#6298). A loop is found here by
// what reaches what, and not by the producer's dominators. *HEADER is the first loop that isn't together. A cycle with
// several entries is no loop.
static bool b2x_loops_together(const WfOptFunc* fn, const WfOptB2FuncOut* out, uint32_t* header, uint32_t* loops)
{
    const uint32_t nb = fn->block_count;
    uint8_t* const around = (uint8_t*)malloc((size_t)nb + 1u);
    uint8_t* const inside = (uint8_t*)malloc((size_t)nb + 1u);
    uint32_t* const stack = (uint32_t*)malloc(((size_t)nb + 1u) * sizeof(uint32_t));
    bool ok = around != NULL && inside != NULL && stack != NULL;
    for (uint32_t ri = 0u; ri < out->rpo_count && ok; ri += 1u)
    {
        const uint32_t h = out->rpo_order[ri];
        const WfOptBlock* const blk = &fn->blocks[h];
        bool entered_again = false;
        for (uint32_t p = 0u; p < blk->pred_count; p += 1u)
        {
            const uint32_t from = fn->preds[blk->pred_off + p];
            entered_again |= from < nb && out->rpo_num[from] != UINT32_MAX && out->rpo_num[from] >= ri;
        }
        if (entered_again && (blk->flags & BUSTER_WF_BB_IRREDUCIBLE) == 0u)
        {
            memset(around, 0, nb);
            memset(inside, 0, nb);
            b2x_reach(fn, 0u, h, false, around, stack);
            for (uint32_t p = 0u; p < blk->pred_count; p += 1u)
            {
                const uint32_t from = fn->preds[blk->pred_off + p];
                if (from < nb && out->rpo_num[from] != UINT32_MAX && around[from] == 0u)
                {
                    inside[h] = 1u;
                    b2x_reach(fn, from, h, true, inside, stack);
                }
            }
            uint32_t count = 0u;
            uint32_t last = ri;
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                if (inside[b] != 0u && out->rpo_num[b] != UINT32_MAX)
                {
                    count += 1u;
                    ok = ok && out->rpo_num[b] >= ri;
                    last = out->rpo_num[b] > last ? out->rpo_num[b] : last;
                }
            }
            ok = ok && (count == 0u || last - ri + 1u == count);
            *loops += count != 0u ? 1u : 0u;
            *header = ok ? *header : h;
        }
    }
    free(around);
    free(inside);
    free(stack);
    return ok;
}

// Whether a function with a cycle has its code in the order of a plain depth-first search, each block's successors first to last,
// and not in the one with the loops together that K-RA numbers places in (#6298). In that one, a loop that turns no time would
// be jumped over. *PLACE is the first that differs.
static bool b2x_layout_searched(const WfOptFunc* fn, const WfOptB2FuncOut* out, uint32_t* place)
{
    const uint32_t nb = fn->block_count;
    const bool cycle = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) == 0u && nb > 1u && fn->inst_count != 0u;
    uint8_t* const seen = (uint8_t*)calloc((size_t)nb + 1u, 1u);
    uint32_t* const path = (uint32_t*)malloc(((size_t)nb + 1u) * sizeof(uint32_t));
    uint32_t* const next = (uint32_t*)calloc((size_t)nb + 1u, sizeof(uint32_t));
    bool ok = seen != NULL && path != NULL && next != NULL;
    uint32_t left = out->rpo_count;
    uint32_t depth = ok && cycle ? 1u : 0u;
    if (depth != 0u)
    {
        path[0] = 0u;
        seen[0] = 1u;
    }
    // The last block of the path that has no successor left is the last of the layout that is still open.
    while (depth != 0u && ok)
    {
        const uint32_t b = path[depth - 1u];
        const WfOptBlock* const blk = &fn->blocks[b];
        if (next[b] < blk->succ_count)
        {
            const uint32_t to = fn->succs[blk->succ_off + next[b]];
            next[b] += 1u;
            if (to < nb && seen[to] == 0u)
            {
                seen[to] = 1u;
                path[depth] = to;
                depth += 1u;
            }
        }
        else
        {
            ok = left != 0u && out->layout[left - 1u] == b;
            left -= left != 0u ? 1u : 0u;
            *place = left;
            depth -= 1u;
        }
    }
    free(seen);
    free(path);
    free(next);
    return ok && (!cycle || left == 0u);
}

// Whether B2's checker (#5834) accepts function FI's operations as they are in S, a planted fault included, and each loop's
// blocks are together and the code is laid out as before that (#6298); ERR says why not.
static bool b2x_accepted(B2xSuite* s, uint32_t fi, WfOptB2VerifyErr* err)
{
    const WfOptFunc* const fn = &s->mod.funcs[fi];
    const WfOptB2FuncOut* const ran = &s->code.outs[fi];
    WfOptB2FuncOut out;
    memset(&out, 0, sizeof(out));
    memset(err, 0, sizeof(*err));
    err->ok = true;
    // The checker reads more than S keeps.
    if (!wf_b2_soa_run_func(&s->code.work, &s->code.soa.funcs[fi], fi, WF_B2_K_ALL, true, &out))
    {
        wf_b2v_fail(err, fi, 0u, out.pmop_count, "K-RA", "not compiled");
    }
    else if (ran->pmops == NULL || ran->pmop_count != out.pmop_count || ran->edge_mop_count != out.edge_mop_count)
    {
        wf_b2v_fail(err, fi, 0u, 0u, "K-RA", "other operations than those that ran");
    }
    else
    {
        memcpy(out.pmops, ran->pmops, out.pmop_count * sizeof(WfOptPhysMop));
        memcpy(out.edge_mops, ran->edge_mops, out.edge_mop_count * sizeof(WfOptPhysMop));
        // The loops are looked for in an order that has been found valid.
        uint32_t header = 0u;
        uint32_t loops = 0u;
        if (wf_b2_verify_live_dce(&s->scratch, fn, fi, &out, err) && !b2x_loops_together(fn, &out, &header, &loops))
        {
            wf_b2v_fail(err, fi, header, loops, "loop order", "the blocks of the loop at this header are apart");
        }
        uint32_t place = 0u;
        if (err->ok && !b2x_layout_searched(fn, &out, &place))
        {
            wf_b2v_fail(err, fi, out.layout[place], place, "layout", "the code isn't laid out in the search's order");
        }
        (void)(err->ok && wf_b2_verify_match(&s->scratch, fn, fi, &out, err) && wf_b2_verify_ra(&s->scratch, fn, fi, &out, err));
    }
    return err->ok;
}

// What became of a function.
typedef struct B2xFinding B2xFinding;
struct B2xFinding
{
    enum B2xVerdict verdict;
    bool accepted;
    WfOptB2VerifyErr err;
};

// Runs case C as b2x_run_case does, and asks the checker.
static B2xFinding b2x_find(B2xSuite* s, const B2xCase* c, uint32_t cap, WfB2iShapes* shapes, uint64_t* runs)
{
    B2xFinding f;
    f.verdict = b2x_run_case(s, c, cap, shapes, runs);
    f.accepted = b2x_accepted(s, s->mod.syms[c->sym].func_idx, &f.err);
    return f;
}

// Reads G's text into MOD, which this makes.
static bool b2x_parse(const B2xGen* g, WfOptModule* mod, char* err, size_t err_cap)
{
    return wf_opt_mod_init_ex(mod, UINT64_C(1) << 30, BUSTER_B2X_CASE_CAP, BUSTER_B2X_CASE_CAP, 1u << 18, 1u << 21, 1u << 16, 1024u) &&
           wf_opt_parse_ir(g->text, strlen(g->text), mod, err, err_cap);
}

// Generates the module, checks its IR and compiles it. Every STEP-th function has a twin with wide values, or with constants for some
// that it has, or none does. False, with a message, if anything fails.
static bool b2x_suite_make(B2xSuite* s, uint32_t step)
{
    char err[256] = "out of memory";
    WfOptIrArena scratch;
    memset(s, 0, sizeof(*s));
    s->gen.text = (char*)malloc(BUSTER_B2X_TEXT_CAP);
    s->gen.cases = (B2xCase*)calloc(BUSTER_B2X_CASE_CAP, sizeof(B2xCase));
    bool ok = s->gen.text != NULL && s->gen.cases != NULL;
    s->gen.beside_step = step;
    if (ok)
    {
        WfOptModule originals;
        memset(&originals, 0, sizeof(originals));
        b2x_generate(&s->gen);
        ok = !s->gen.failed && b2x_parse(&s->gen, &originals, err, sizeof(err)) && b2x_add_twins(&s->gen, &originals, err, sizeof(err));
        wf_opt_mod_destroy(&originals);
        ok = ok && b2x_parse(&s->gen, &s->mod, err, sizeof(err)) && b2x_find_cases(&s->gen, &s->mod);
    }
    if (ok && wf_opt_ir_arena_init(&scratch, UINT64_C(64) << 20))
    {
        const WfOptVerifyResult vr = wf_opt_verify_module(&scratch, &s->mod);
        ok = vr.ok;
        snprintf(err, sizeof(err), "%.60s, row %u: %.120s", vr.ok ? "" : wf_opt_mod_sym_name(&s->mod, s->mod.funcs[vr.func_idx].sym_id), vr.inst_idx, vr.msg);
        wf_opt_ir_arena_destroy(&scratch);
    }
    if (!ok)
    {
        fprintf(stderr, "[exec] FAIL: the generated module: %s\n", err);
    }
    else if (!b2x_compile(&s->code, &s->mod) && s->code.outs == NULL)
    {
        fprintf(stderr, "[exec] FAIL: out of memory for the generated functions\n");
        ok = false;
    }
    return ok;
}

// Gives the finished module's memory addresses from FIRST on, and both states theirs.
static bool b2x_suite_ready(B2xSuite* s, uint64_t first)
{
    wf_interp_open(&s->fresh, &s->mod, first, 0u, &s->fresh_res);
    s->globals = s->fresh.obj_count;
    b2x_open(&s->pair, &s->mod, &s->code, first, BUSTER_B2X_STEPS);
    return s->fresh_res.ok && s->pair.ir_res.ok && s->pair.machine_res.ok && wf_opt_ir_arena_init(&s->scratch, UINT64_C(16) << 20);
}

static void b2x_suite_close(B2xSuite* s)
{
    b2x_close(&s->pair);
    wf_interp_close(&s->fresh);
    wf_opt_interp_result_destroy(&s->fresh_res);
    wf_opt_ir_arena_destroy(&s->scratch);
    b2x_free(&s->code);
    wf_opt_mod_destroy(&s->mod);
    free(s->gen.text);
    free(s->gen.cases);
}

// ---------------------------------------------------------------------------
// 4. Seeded faults
// ---------------------------------------------------------------------------

// What a wrong selection or a wrong register looks like in the allocated operations. Each fault is alone in its function,
// and some input must show it.
enum B2xFault
{
    B2X_FAULT_ADD_SUB,
    B2X_FAULT_CONDITION,
    B2X_FAULT_SUB_SWAP, // K-Match and K-RA run on the row with its operands swapped, against the row as it is
    B2X_FAULT_DISP,
    B2X_FAULT_ARG_REG,
    B2X_FAULT_IMMEDIATE,
    B2X_FAULT_EDGE_MOVE,
    B2X_FAULT_HOME_MOVE, // behind a block's rows, for a home that it writes
    B2X_FAULT_WIDE_HALF, // of a move of 64 bytes or of a mask, or 16 bytes of a wide register or value spilled or reloaded
    B2X_FAULT_WIDE_RELOAD, // of more than 16 bytes or of a mask, dropped
    B2X_FAULT_VECTOR, // another operation with the same operands, or a test of masks that asks the other question
    B2X_FAULT_VECTOR_IMMEDIATE,
    B2X_FAULT_THIRD_REGISTER, // a result in its first operand's
    B2X_FAULT_MASK_REGISTER, // a comparison or a blend by the mask in another register
    B2X_FAULT_MASK_DROPPED, // or by none
    B2X_FAULT_TEST_SWAP, // whether every lane set is active instead of every active one set
    B2X_FAULT_CONSTANT, // of 32 or 64 bytes, with half its pieces
    B2X_FAULT_LANES_OTHER, // a gather or a scatter by another mask
    B2X_FAULT_LANES_NONE, // or by what k7 has without a move
    B2X_FAULT_LANES_SWAPPED, // two of them by each other's
    B2X_FAULT_GATHER_INDEX, // a gather into its index's register
    B2X_FAULT_ACCESS_SCALE, // of the index of a load, a gather or a scatter
    B2X_FAULT_INDEX_SIZE, // a gather or a scatter by an index's vector of another size
    B2X_FAULT_WRITTEN_OVER, // a fused operation or a permute of two tables that takes its first register for another operand
    B2X_FAULT_OPERANDS, // or has a factor in the sum's place, or the tables exchanged
    B2X_FAULT_COUNT,
};

typedef struct B2xFaultTally B2xFaultTally;
struct B2xFaultTally
{
    const char* name;
    uint32_t seeded;
    uint32_t rejected;
};

typedef struct B2xFaults B2xFaults;
struct B2xFaults
{
    B2xSuite* suite;
    const B2xCase* c;
    B2xFaultTally tally[B2X_FAULT_COUNT];
    uint64_t runs;
    uint32_t shown;
};

// Whether an input shows what is planted now.
static bool b2x_shows(B2xFaults* f)
{
    return b2x_run_case(f->suite, f->c, BUSTER_B2X_RUN_CAP, NULL, &f->runs) != B2X_MATCH;
}

static void b2x_note_fault(B2xFaults* f, enum B2xFault kind, bool rejected, const char* where, uint32_t at)
{
    B2xFaultTally* const t = &f->tally[kind];
    t->seeded += 1u;
    t->rejected += rejected ? 1u : 0u;
    if (!rejected && f->shown < 20u)
    {
        fprintf(stderr, "[exec] FAIL: fault not seen: %s in %s, %s %u\n", t->name, f->c->name, where, at);
        f->shown += 1u;
    }
}

static void b2x_try_fault(B2xFaults* f, enum B2xFault kind, const char* where, uint32_t at)
{
    b2x_note_fault(f, kind, b2x_shows(f), where, at);
}

static bool b2x_has_displacement(const WfOptPhysMop* pm)
{
    // The address of a symbol or a block as an argument or a value has none.
    const bool names = pm->op == WF_MOP2_LEA_RIP || pm->op == WF_MOP2_LEA_BLOCK || (pm->op == WF_MOP2_ARG_MOV && (pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u);
    return (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u && (pm->flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) == 0u && !names && pm->op != WF_MOP2_LEA_FRAME &&
           pm->op != WF_MOP2_SPILL_STORE && pm->op != WF_MOP2_RELOAD_LOAD;
}

// The call's next argument in a register of ARG_MOV K's class that is another value, or 0. One argument alone in a wrong
// register changes nothing where the allocator had already put the value in the right one, so two change places.
static uint32_t b2x_other_argument(const WfOptB2FuncOut* out, uint32_t k)
{
    uint32_t other = 0u;
    for (uint32_t j = k + 1u; j < out->pmop_count && out->pmops[j].op != WF_MOP2_CALL_REL && out->pmops[j].op != WF_MOP2_CALL_IND && other == 0u; j += 1u)
    {
        const bool same_class = ((out->pmops[j].cc_scale ^ out->pmops[k].cc_scale) & BUSTER_WF_B2_XMM_BASE) == 0u;
        other = out->pmops[j].op == WF_MOP2_ARG_MOV && same_class && out->vmops[out->pcerts[j].vmop].v_src0 != out->vmops[out->pcerts[k].vmop].v_src0 ? j : 0u;
    }
    return other;
}

// Whether the register that PM fills from a spill slot behind AT operations of OUT has that slot's value already: K-RA reloads one for each use.
static bool b2x_holds_reload(const WfOptB2FuncOut* out, const WfOptPhysMop* pm, uint32_t at)
{
    bool holds = false;
    bool ends = false;
    for (uint32_t k = at; k > 0u && !holds && !ends; k -= 1u)
    {
        const WfOptPhysMop* const before = &out->pmops[k - 1u];
        const bool same_slot = before->disp == pm->disp && before->width == pm->width;
        holds = same_slot && ((before->op == WF_MOP2_RELOAD_LOAD && before->dst_reg == pm->dst_reg) || (before->op == WF_MOP2_SPILL_STORE && before->src0_reg == pm->dst_reg));
        ends = before->dst_reg == pm->dst_reg || wf_b2v_clobbers(before->op);
    }
    return holds;
}

// Another operation for WHAT: a shift the other way, or without the sign, in lanes of the same size, and else the one before it of its
// shape, and with its immediates, that has an instruction for WIDTH bytes if WHAT has. That is one for smaller lanes as a rule, which shows
// in the lowest too.
static uint32_t b2x_other_vec(uint32_t what, uint32_t width)
{
    const bool shifts = wf_ir_vec_shapes[what] == WF_VEC_SHAPE_SHIFT_BY;
    uint32_t other = shifts ? WF_VEC_PSLLWI + (what - WF_VEC_PSLLWI + 6u) % 9u : what;
    bool same = shifts;
    while (!same)
    {
        other = (other + WF_VEC_COUNT - 1u) % WF_VEC_COUNT;
        same = wf_ir_vec_shapes[other] == wf_ir_vec_shapes[what] && wf_ir_vec_last_imm(other) == wf_ir_vec_last_imm(what) &&
               (width > 16u ? wf_vi_of_vec[other] != WF_VI_NONE : (wf_ir_vec_sse[other] == 0u) == (wf_ir_vec_sse[what] == 0u));
    }
    return other;
}

// What is known about the mask of an operation, whatever the inputs are.
enum B2xLanes
{
    B2X_LANES_ANY,
    B2X_LANES_SOME, // a constant, or some of one's
    B2X_LANES_EVERY,
    B2X_LANES_NONE, // the operation does nothing, so the rest of it doesn't matter
};

// The same of operation AT of OUT, if it accesses memory under a mask, compresses, expands or moves a mask to k7.
static enum B2xLanes b2x_lanes(const WfOptFunc* fn, const WfOptB2FuncOut* out, uint32_t at)
{
    const WfOptPhysMop* const pm = &out->pmops[at];
    const uint8_t shape = pm->op == WF_MOP2_VEC ? wf_ir_vec_shapes[wf_ir_vec_what((uint32_t)pm->imm32)] : (uint8_t)WF_VEC_SHAPE_HALF;
    enum B2xLanes lanes = B2X_LANES_ANY;
    if (pm->op == WF_MOP2_MASK_IN || shape >= WF_VEC_SHAPE_PACK)
    {
        uint32_t row = out->vmops[out->pcerts[at].vmop].ir_id;
        const uint8_t op = fn->insts[row].op;
        while (op == WF_IR_OP_VEC_SCATTER && fn->insts[row].op != WF_IR_OP_VEC_MASK)
        {
            row -= 1u;
        }
        const bool first = op == WF_IR_OP_VEC_SCATTER || op == WF_IR_OP_VEC_MASK;
        const bool second = op == WF_IR_OP_VEC_LOAD || op == WF_IR_OP_VEC_BIN;
        const uint32_t v = first ? fn->insts[row].op0 : second ? fn->insts[row].op1 : fn->insts[row].op2;
        const WfOptInst* const mask = &fn->insts[v];
        const uint64_t word = fn->aux[v].imm_u64;
        const uint32_t count = shape == WF_VEC_SHAPE_PACK ? pm->width / wf_ir_vec_lanes[wf_ir_vec_what((uint32_t)pm->imm32)] : 64u;
        const uint32_t what = mask->op == WF_IR_OP_VEC_BIN ? wf_ir_vec_what(wf_ir_aux_lo(word)) : (uint32_t)WF_VEC_COUNT;
        const bool none = mask->op == WF_IR_OP_ICONST ? word == 0u : what == WF_VEC_KANDN && mask->op0 == mask->op1;
        const bool part = what == WF_VEC_KAND && fn->insts[mask->op1].op == WF_IR_OP_ICONST;
        lanes = none ? B2X_LANES_NONE : mask->op != WF_IR_OP_ICONST ? (part ? B2X_LANES_SOME : B2X_LANES_ANY) : word == UINT64_MAX >> (64u - count) ? B2X_LANES_EVERY : B2X_LANES_SOME;
    }
    return lanes;
}

// The move to k7 that is operation AT of OUT, for a gather or a scatter behind it.
static void b2x_fault_lanes(B2xFaults* f, WfOptB2FuncOut* out, uint32_t at)
{
    WfOptPhysMop* const pm = &out->pmops[at];
    const WfOptPhysMop was = *pm;
    if ((was.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
    {
        // Without its highest lane. One below it can store where another one always does as well.
        pm->disp ^= (int32_t)(0x80000000u >> __builtin_clz((uint32_t)was.disp));
        b2x_try_fault(f, B2X_FAULT_LANES_OTHER, "operation", at);
    }
    else
    {
        // As for a comparison's mask, in b2x_fault_vector.
        bool shows = false;
        pm->flags = 0u;
        for (uint8_t r = BUSTER_WF_B2_KMASK_BASE + 1u; r < BUSTER_WF_B2_KMASK_IN && !shows; r += 1u)
        {
            pm->src1_reg = r;
            shows = r != was.src1_reg && b2x_shows(f);
        }
        b2x_note_fault(f, B2X_FAULT_LANES_OTHER, shows, "operation", at);
    }
    *pm = was;
    pm->op = WF_MOP2_NOP;
    b2x_try_fault(f, B2X_FAULT_LANES_NONE, "operation", at);
    *pm = was;
    uint32_t next = at + 1u;
    while (next < out->pmop_count && (out->pmops[next].op != WF_MOP2_MASK_IN || (out->pmops[next].src1_reg == was.src1_reg && out->pmops[next].disp == was.disp)))
    {
        next += 1u;
    }
    const WfOptPhysMop second = out->pmops[next < out->pmop_count ? next : at];
    if (next < out->pmop_count && second.width == was.width)
    {
        *pm = second;
        out->pmops[next] = was;
        b2x_try_fault(f, B2X_FAULT_LANES_SWAPPED, "operation", at);
        *pm = was;
        out->pmops[next] = second;
    }
}

// Exchanges registers A and B in the operations of OUT from number FROM on.
static void b2x_exchange_from(WfOptB2FuncOut* out, uint32_t from, uint8_t a, uint8_t b)
{
    for (uint32_t k = from; k < out->pmop_count; k += 1u)
    {
        uint8_t* const fields[4] = { &out->pmops[k].dst_reg, &out->pmops[k].src0_reg, &out->pmops[k].src1_reg, &out->pmops[k].idx_reg };
        for (uint32_t r = 0u; r < 4u; r += 1u)
        {
            *fields[r] = *fields[r] == a ? b : *fields[r] == b ? a : *fields[r];
        }
    }
}

// What only an operation on memory can have wrong. Operation AT of OUT is one with mask LANES.
static void b2x_fault_access(B2xFaults* f, WfOptB2FuncOut* out, uint32_t at, enum B2xLanes lanes)
{
    WfOptPhysMop* const pm = &out->pmops[at];
    const WfOptPhysMop was = *pm;
    const uint8_t shape = wf_ir_vec_shapes[wf_ir_vec_what((uint32_t)was.imm32)];
    if (shape == WF_VEC_SHAPE_GATHER)
    {
        // In one block the two registers change places behind it, so that an index that dies here loses nothing by it.
        const uint32_t from = out->rpo_count == 1u ? at + 1u : out->pmop_count;
        b2x_exchange_from(out, from, was.dst_reg, was.src1_reg);
        pm->dst_reg = was.src1_reg;
        b2x_try_fault(f, B2X_FAULT_GATHER_INDEX, "operation", at);
        *pm = was;
        b2x_exchange_from(out, from, was.dst_reg, was.src1_reg);
    }
    if (shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER)
    {
        // With twice the size an instruction can have two lanes more, which a constant mask doesn't have.
        pm->cc_scale = was.cc_scale > 16u ? was.cc_scale / 2u : lanes == B2X_LANES_ANY ? 32u : 64u;
        b2x_try_fault(f, B2X_FAULT_INDEX_SIZE, "operation", at);
        *pm = was;
        pm->imm32 = (int32_t)wf_ir_vec_pack(wf_ir_vec_what((uint32_t)was.imm32), wf_ir_vec_imm((uint32_t)was.imm32) ^ 1u);
        b2x_try_fault(f, B2X_FAULT_ACCESS_SCALE, "operation", at);
        *pm = was;
    }
    else if (shape == WF_VEC_SHAPE_LOAD && was.src1_reg != BUSTER_WF_B2_REG_NONE)
    {
        pm->cc_scale = wf_b2_pack_cc_scale(0u, wf_b2_unpack_scale(was.cc_scale) ^ 1u, false);
        b2x_try_fault(f, B2X_FAULT_ACCESS_SCALE, "operation", at);
        *pm = was;
    }
}

// Vector operation PM with mask LANES, which is number AT and writes to a register of its own, to the flags or to memory.
static void b2x_fault_vector(B2xFaults* f, WfOptPhysMop* pm, uint32_t at, enum B2xLanes known)
{
    const WfOptPhysMop was = *pm;
    const uint32_t what = wf_ir_vec_what((uint32_t)was.imm32);
    const uint32_t imm = wf_ir_vec_imm((uint32_t)was.imm32);
    const uint32_t other = b2x_other_vec(what, was.width);
    const uint8_t shape = wf_ir_vec_shapes[what];
    const bool scatters = shape == WF_VEC_SHAPE_SCATTER;
    const bool whole = shape == WF_VEC_SHAPE_PACK ? known == B2X_LANES_EVERY : (shape == WF_VEC_SHAPE_LOAD || shape == WF_VEC_SHAPE_STORE) && was.idx_reg == BUSTER_WF_B2_REG_NONE; // lanes of any size do
    const bool shifts = shape == WF_VEC_SHAPE_SHIFT_BY || shape == WF_VEC_SHAPE_KSHIFT;
    const uint32_t bits = shape == WF_VEC_SHAPE_KSHIFT ? 8u * was.width : 8u * wf_ir_vec_lanes[what];
    const bool still = shifts && imm == 0u; // it gives its operand, as in lanes of any other size
    const bool zeros = shifts && imm >= bits && (shape == WF_VEC_SHAPE_KSHIFT || (what < WF_VEC_PSRAWI && other < WF_VEC_PSRAWI)); // whichever way
    const uint32_t constant = wf_ir_vec_last_imm(what) == 7u ? 3u : 11u;
    const bool settled = shape == WF_VEC_SHAPE_CMP && (imm & constant) == constant; // never or always, in lanes of any size
    WfOptPhysMop* const next = pm + 1u; // of a test, the operation that reads its flags
    if (shape == WF_VEC_SHAPE_KTEST)
    {
        next->cc_scale ^= wf_b2_mask_cc(WF_VEC_KANY) ^ wf_b2_mask_cc(WF_VEC_KALL);
        b2x_try_fault(f, B2X_FAULT_VECTOR, "operation", at);
        next->cc_scale ^= wf_b2_mask_cc(WF_VEC_KANY) ^ wf_b2_mask_cc(WF_VEC_KALL);
    }
    else if (other != what && !still && !zeros && !settled && !whole)
    {
        pm->imm32 = (int32_t)wf_ir_vec_pack(other, imm);
        b2x_try_fault(f, B2X_FAULT_VECTOR, "operation", at);
    }
    // One more or less is the same for a count past the lane's end. b2x_fault_access changes a scale.
    if (wf_ir_vec_last_imm(what) != 0u && (!shifts || imm < bits) && !wf_ir_vec_is_memory(what))
    {
        pm->imm32 = (int32_t)wf_ir_vec_pack(what, imm ^ 1u);
        b2x_try_fault(f, B2X_FAULT_VECTOR_IMMEDIATE, "operation", at);
    }
    *pm = was;
    if (was.dst_reg != was.src0_reg && wf_b2_reg_rclass(was.dst_reg) == wf_b2_reg_rclass(was.src0_reg) && !still)
    {
        pm->dst_reg = was.src0_reg;
        b2x_try_fault(f, B2X_FAULT_THIRD_REGISTER, "operation", at);
        *pm = was;
    }
    const bool never = settled && (imm & 4u) == 0u; // under any mask
    uint8_t* const lanes = shape == WF_VEC_SHAPE_PACK ? &pm->src1_reg : &pm->idx_reg; // a scatter's value is there
    const uint8_t mask = *lanes;
    if (mask != BUSTER_WF_B2_REG_NONE && !never && !scatters)
    {
        // One of the others: a mask that the result is a part of, which another one may have, gives the same.
        bool shows = false;
        for (uint8_t r = BUSTER_WF_B2_KMASK_BASE + 1u; r < BUSTER_WF_B2_KMASK_IN && !shows; r += 1u)
        {
            *lanes = r;
            shows = r != mask && b2x_shows(f);
        }
        b2x_note_fault(f, B2X_FAULT_MASK_REGISTER, shows, "operation", at);
        *lanes = BUSTER_WF_B2_REG_NONE;
        b2x_try_fault(f, B2X_FAULT_MASK_DROPPED, "operation", at);
        *pm = was;
    }
    if (shape == WF_VEC_SHAPE_KTEST && what == WF_VEC_KALL && was.src1_reg != BUSTER_WF_B2_REG_NONE && was.src1_reg != was.src0_reg)
    {
        pm->src0_reg = was.src1_reg;
        pm->src1_reg = was.src0_reg;
        b2x_try_fault(f, B2X_FAULT_TEST_SWAP, "operation", at);
        *pm = was;
    }
}

// Operation PM, which is number AT among WHERE's, if it is a constant of 32 or 64 bytes whose two halves have pieces of their own.
static void b2x_fault_constant(B2xFaults* f, WfOptPhysMop* pm, const char* where, uint32_t at)
{
    const WfOptPhysMop was = *pm;
    const bool constant = was.op == WF_MOP2_MOV_FCONST || (was.op == WF_MOP2_ARG_MOV && (was.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u);
    if (constant && was.width > 16u && was.imm32 > 1)
    {
        const WfOptFunc* const fn = &f->suite->mod.funcs[f->suite->mod.syms[f->c->sym].func_idx];
        const WfOptConst128* const pieces = &fn->const_pool[was.disp];
        pm->imm32 = was.imm32 / 2;
        if (memcmp(pieces, pieces + pm->imm32, (size_t)pm->imm32 * sizeof(*pieces)) != 0)
        {
            b2x_try_fault(f, B2X_FAULT_CONSTANT, where, at);
        }
        *pm = was;
    }
}

// Whether an operation before number AT stores to the spill slot that it does. A register that several operations in a row borrow is
// saved for each, and its slot has the value already.
static bool b2x_stored_before(const WfOptB2FuncOut* out, uint32_t at)
{
    bool stored = false;
    for (uint32_t k = 0u; k < at && !stored; k += 1u)
    {
        stored = out->pmops[k].op == WF_MOP2_SPILL_STORE && out->pmops[k].disp == out->pmops[at].disp;
    }
    return stored;
}

// The bytes of FN's smallest mask, or 0 without one.
static uint32_t b2x_least_mask(const WfOptFunc* fn)
{
    uint32_t least = 0u;
    for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
    {
        const uint32_t bytes = wf_ir_type_is_mask(fn->insts[i].ty) ? wf_ir_type_bytes(fn->insts[i].ty) : 0u;
        least = bytes != 0u && (least == 0u || bytes < least) ? bytes : least;
    }
    return least;
}

// Operation AT of OUT, a fused one or a permute of two tables: the other instruction for the same registers, vfmadd231 for 213 or vpermi2 for
// vpermt2, and two registers exchanged, a factor's with the sum's or the two tables'. Neither changes anything where the two hold one value.
static void b2x_fault_over(B2xFaults* f, WfOptB2FuncOut* out, uint32_t at)
{
    WfOptPhysMop* const pm = &out->pmops[at];
    const WfOptPhysMop was = *pm;
    const WfOptMop* const m = &out->vmops[out->pcerts[at].vmop];
    const uint32_t what = wf_ir_vec_what((uint32_t)was.imm32);
    const uint32_t first = wf_ir_vec_imm((uint32_t)was.imm32);
    const bool fused = wf_ir_vec_shapes[what] == WF_VEC_SHAPE_FUSED;
    if (m->v_src0 != (fused ? m->v_src2 : m->v_src1))
    {
        pm->imm32 = (int32_t)wf_ir_vec_pack(what, fused ? (first == 2u ? 0u : 2u) : first ^ 1u);
        b2x_try_fault(f, B2X_FAULT_WRITTEN_OVER, "operation", at);
        *pm = was;
    }
    // Where the IR's second and third operand are, or for c in front its first and its third.
    const uint32_t places[2] = { fused && first == 2u ? 0u : fused || first == 1u ? 1u : 0u, fused && first == 2u ? 1u : 2u };
    uint8_t* const fields[3] = { &pm->src0_reg, &pm->src1_reg, &pm->idx_reg };
    const uint32_t values[3] = { m->v_src0, m->v_src1, m->v_src2 };
    if (values[places[0]] != values[places[1]])
    {
        const uint8_t reg = *fields[places[0]];
        *fields[places[0]] = *fields[places[1]];
        *fields[places[1]] = reg;
        b2x_try_fault(f, B2X_FAULT_OPERANDS, "operation", at);
        *pm = was;
    }
}

static void b2x_fault_pmop(B2xFaults* f, WfOptB2FuncOut* out, uint32_t at)
{
    WfOptPhysMop* const pm = &out->pmops[at];
    const WfOptPhysMop was = *pm;
    const enum B2xLanes lanes = b2x_lanes(&f->suite->mod.funcs[f->suite->mod.syms[f->c->sym].func_idx], out, at);
    if (was.op == WF_MOP2_ADD_RR || was.op == WF_MOP2_SUB_RR)
    {
        pm->op = was.op == WF_MOP2_ADD_RR ? WF_MOP2_SUB_RR : WF_MOP2_ADD_RR;
        b2x_try_fault(f, B2X_FAULT_ADD_SUB, "operation", at);
        *pm = was;
    }
    if (wf_b2i_is_cond(was.op))
    {
        pm->cc_scale ^= 1u;
        b2x_try_fault(f, B2X_FAULT_CONDITION, "operation", at);
        *pm = was;
    }
    // A copy from a frame slot keeps the source displacement in imm32. When the destination
    // is also on the frame, exercise each displacement separately.
    const bool frame_source = was.op == WF_MOP2_COPY && wf_b2_copy_frame_bytes(was.cc_scale) != 0u;
    if (frame_source)
    {
        pm->imm32 += 8;
        b2x_try_fault(f, B2X_FAULT_DISP, "copy source", at);
        *pm = was;
    }
    const bool frame_target = was.op == WF_MOP2_COPY && (was.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    if (frame_target || (!frame_source && b2x_has_displacement(&was) && lanes != B2X_LANES_NONE))
    {
        pm->disp += 8;
        b2x_try_fault(f, B2X_FAULT_DISP, "operation", at);
        *pm = was;
    }
    const uint32_t other = was.op == WF_MOP2_ARG_MOV ? b2x_other_argument(out, at) : 0u;
    if (other != 0u)
    {
        WfOptPhysMop* const second = &out->pmops[other];
        const uint8_t theirs = second->cc_scale;
        pm->cc_scale = (uint8_t)((was.cc_scale & ~31u) | (theirs & 31u));
        second->cc_scale = (uint8_t)((theirs & ~31u) | (was.cc_scale & 31u));
        b2x_try_fault(f, B2X_FAULT_ARG_REG, "operation", at);
        second->cc_scale = theirs;
        *pm = was;
    }
    if ((was.flags & BUSTER_WF_PMOP_F_EDGE_MOVE) != 0u)
    {
        pm->op = WF_MOP2_NOP;
        b2x_try_fault(f, B2X_FAULT_HOME_MOVE, "operation", at);
        *pm = was;
    }
    const bool spills = was.op == WF_MOP2_SPILL_STORE || was.op == WF_MOP2_RELOAD_LOAD;
    const bool moves = was.op == WF_MOP2_LOAD || was.op == WF_MOP2_STORE || was.op == WF_MOP2_MOV_RR || was.op == WF_MOP2_PARAM_IN || was.op == WF_MOP2_ARG_MOV || was.op == WF_MOP2_STK_ARG || was.op == WF_MOP2_RET;
    const uint8_t moved = was.op == WF_MOP2_STORE ? was.idx_reg : was.op == WF_MOP2_SPILL_STORE ? was.src0_reg : was.dst_reg;
    const bool mask = (spills || moves) && wf_b2_reg_rclass(moved) == WF_B2_RC_K;
    const uint32_t least = mask ? b2x_least_mask(&f->suite->mod.funcs[f->suite->mod.syms[f->c->sym].func_idx]) : 0u;
    const bool again = mask && was.op == WF_MOP2_SPILL_STORE && b2x_stored_before(out, at);
    if (mask ? least > 1u && !again : was.width > 16u && (spills || (was.width == 64u && moves)))
    {
        // K-Emit has a place for a spill slot of 32 or 64 bytes only if the operation has as many. All masks have eight there.
        pm->width = (uint8_t)(mask ? least / 2u : spills ? 16u : 32u);
        b2x_try_fault(f, B2X_FAULT_WIDE_HALF, "operation", at);
        *pm = was;
    }
    if ((mask || was.width > 16u) && was.op == WF_MOP2_RELOAD_LOAD && !b2x_holds_reload(out, &was, at))
    {
        pm->op = WF_MOP2_NOP;
        b2x_try_fault(f, B2X_FAULT_WIDE_RELOAD, "operation", at);
        *pm = was;
    }
    if ((was.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u && (was.flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u && was.op >= WF_MOP2_ADD_RR && was.op <= WF_MOP2_XOR_RM)
    {
        pm->disp ^= 0x7F;
        b2x_try_fault(f, B2X_FAULT_IMMEDIATE, "operation", at);
        *pm = was;
    }
    if (was.op == WF_MOP2_VEC && (was.width > 16u || wf_ir_vec_sse[wf_ir_vec_what((uint32_t)was.imm32)] == 0u) && lanes != B2X_LANES_NONE)
    {
        b2x_fault_vector(f, pm, at, lanes);
    }
    if (was.op == WF_MOP2_VEC && wf_ir_vec_overwrites(wf_ir_vec_what((uint32_t)was.imm32)))
    {
        b2x_fault_over(f, out, at);
    }
    if (was.op == WF_MOP2_VEC && (was.flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u && lanes != B2X_LANES_NONE)
    {
        b2x_fault_access(f, out, at, lanes);
    }
    if (was.op == WF_MOP2_MASK_IN && lanes != B2X_LANES_NONE)
    {
        b2x_fault_lanes(f, out, at);
    }
    b2x_fault_constant(f, pm, "operation", at);
}

// The COUNT moves from FIRST on of an edge behind a block that ends at operation END. The block can end with the store of a value that it made in the very
// register which the first of them fills from that slot.
static void b2x_fault_edge(B2xFaults* f, WfOptB2FuncOut* out, uint32_t first, uint32_t count, uint32_t end)
{
    for (uint32_t k = first; k < first + count; k += 1u)
    {
        const WfOptPhysMop was = out->edge_mops[k];
        if (k != first || was.op != WF_MOP2_RELOAD_LOAD || !b2x_holds_reload(out, &was, end))
        {
            out->edge_mops[k].op = WF_MOP2_NOP;
            b2x_try_fault(f, B2X_FAULT_EDGE_MOVE, "edge move", k);
            out->edge_mops[k] = was;
        }
        b2x_fault_constant(f, &out->edge_mops[k], "edge move", k);
    }
}

static void b2x_fault_func(B2xFaults* f)
{
    B2xSuite* const s = f->suite;
    const uint32_t fi = s->mod.syms[f->c->sym].func_idx;
    const WfOptFunc* const fn = &s->mod.funcs[fi];
    WfOptB2FuncOut* const out = &s->code.outs[fi];
    for (uint32_t k = 0u; k < out->pmop_count; k += 1u)
    {
        b2x_fault_pmop(f, out, k);
    }
    // Without any move the edges' tables have nothing.
    for (uint32_t ri = 0u; ri < out->rpo_count && out->edge_mop_count != 0u; ri += 1u)
    {
        const uint32_t b = out->rpo_order[ri];
        for (uint32_t e = fn->blocks[b].succ_off; e < fn->blocks[b].succ_off + fn->blocks[b].succ_count; e += 1u)
        {
            b2x_fault_edge(f, out, out->edge_mop_off[e], out->edge_mop_cnt[e], out->bb_pmop_off[b] + out->bb_pmop_cnt[b]);
        }
    }
    WfOptSoAFunc* const sf = &s->code.soa.funcs[fi];
    for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
    {
        if (fn->insts[i].op == WF_IR_OP_SUB && fn->insts[i].op0 != fn->insts[i].op1)
        {
            const WfOptB2FuncOut was = *out;
            const size_t used = s->code.arena.used;
            sf->op0[i] = fn->insts[i].op1;
            sf->op1[i] = fn->insts[i].op0;
            if (b2x_compile_func(&s->code, &s->mod, fi, out))
            {
                b2x_try_fault(f, B2X_FAULT_SUB_SWAP, "row", i);
            }
            *out = was;
            s->code.arena.used = used;
            sf->op0[i] = fn->insts[i].op0;
            sf->op1[i] = fn->insts[i].op1;
        }
    }
}

// ---------------------------------------------------------------------------
// 5. The suite
// ---------------------------------------------------------------------------

static void b2x_add_shapes(WfB2iShapes* to, const WfB2iShapes* from)
{
    uint64_t* const t = (uint64_t*)to;
    const uint64_t* const f = (const uint64_t*)from;
    for (size_t i = 0u; i < sizeof(*to) / sizeof(uint64_t); i += 1u)
    {
        t[i] += f[i];
    }
}

static const char* const b2x_form_names[WF_B2I_FORM_IMM] = { "register", "[base]", "[base + index]", "[rip]", "[frame]", "[spill slot]" };

// Whether the matching functions ran every shape of operation that B2 makes of MOD: operation, width, operand form and
// condition. A shape they did not run is a pattern the generator lacks.
static bool b2x_covers(const WfB2iShapes* ran, const WfOptModule* mod)
{
    WfB2iShapes* const has = (WfB2iShapes*)calloc(1u, sizeof(WfB2iShapes));
    B2xCode code;
    bool ok = has != NULL && b2x_compile(&code, mod);
    uint32_t shapes = 0u;
    uint32_t missing = 0u;
    for (uint32_t fi = 0u; fi < mod->func_count && ok; fi += 1u)
    {
        const WfOptB2FuncOut* const out = &code.outs[fi];
        for (uint32_t k = 0u; k < out->pmop_count + out->edge_mop_count; k += 1u)
        {
            wf_b2i_count(has, k < out->pmop_count ? &out->pmops[k] : &out->edge_mops[k - out->pmop_count]);
        }
    }
    for (uint32_t op = 0u; op < WF_MOP2_OP_COUNT && ok; op += 1u)
    {
        for (uint32_t k = 0u; k < WF_B2I_FORM_COUNT * BUSTER_WF_B2I_WIDTHS; k += 1u)
        {
            const uint32_t form = k / BUSTER_WF_B2I_WIDTHS;
            const uint32_t width = k % BUSTER_WF_B2I_WIDTHS;
            const uint64_t n = has->ran[op][form][width];
            shapes += n != 0u ? 1u : 0u;
            if (n != 0u && ran->ran[op][form][width] == 0u)
            {
                fprintf(stderr, "[exec] FAIL: no generated function runs %s of width %u with %s%s, which the module has %llu times\n", wf_b2i_op_name((uint8_t)op),
                        width == 0u ? 0u : 1u << (width - 1u), b2x_form_names[form % WF_B2I_FORM_IMM], form >= WF_B2I_FORM_IMM ? " and an immediate" : "", (unsigned long long)n);
                missing += 1u;
            }
        }
        for (uint32_t cc = 0u; cc < BUSTER_WF_B2I_KINDS; cc += 1u)
        {
            const uint64_t n = has->cond[op][cc];
            shapes += n != 0u ? 1u : 0u;
            if (n != 0u && ran->cond[op][cc] == 0u)
            {
                fprintf(stderr, "[exec] FAIL: no generated function runs %s with condition or instruction %u, which the module has %llu times\n", wf_b2i_op_name((uint8_t)op), cc, (unsigned long long)n);
                missing += 1u;
            }
        }
    }
    if (ok)
    {
        printf("[exec] %u shapes of operation in the module, %u of them not run by a generated function\n", shapes, missing);
        b2x_free(&code);
    }
    free(has);
    return ok && missing == 0u;
}

static void b2x_print_ops(const WfOptB2FuncOut* out, const WfOptPhysMop* ops, const WfOptPhysCert* certs, uint32_t count)
{
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        const WfOptPhysMop* const pm = &ops[k];
        const uint8_t regs[4] = { pm->dst_reg, pm->src0_reg, pm->src1_reg, pm->idx_reg };
        printf("  %-12s width %-2u cc/scale %02x flags %02x regs", wf_b2i_op_name(pm->op), pm->width, pm->cc_scale, pm->flags);
        for (uint32_t r = 0u; r < 4u; r += 1u)
        {
            printf(regs[r] == BUSTER_WF_B2_REG_NONE ? "  -" : " %2u", regs[r]);
        }
        printf(" disp %d imm %d", pm->disp, pm->imm32);
        if (certs[k].vmop != BUSTER_WF_B2_VMOP_NONE)
        {
            printf(" ; %%%u", out->vmops[certs[k].vmop].ir_id);
        }
        printf("\n");
    }
}

// Prints function NAME's IR and machine operations, runs it and says what differs. True when the function matches.
static bool b2x_show(const char* name)
{
    B2xSuite* const s = (B2xSuite*)calloc(1u, sizeof(B2xSuite));
    const bool ok = s != NULL && b2x_suite_make(s, 1u) && b2x_suite_ready(s, BUSTER_WF_INTERP_VA_OBJ_BASE);
    const B2xCase* c = NULL;
    enum B2xVerdict v = B2X_GIVEN_UP;
    for (uint32_t i = 0u; ok && i < s->gen.count; i += 1u)
    {
        c = strcmp(s->gen.cases[i].name, name) == 0 ? &s->gen.cases[i] : c;
    }
    if (c == NULL)
    {
        fprintf(stderr, "[exec] FAIL: no generated function is called %s\n", name);
    }
    else
    {
        const uint32_t fi = s->mod.syms[c->sym].func_idx;
        const WfOptFunc* const fn = &s->mod.funcs[fi];
        const WfOptB2FuncOut* const out = &s->code.outs[fi];
        const size_t cap = (size_t)1u << 20;
        char* const text = (char*)malloc(cap);
        size_t len = 0u;
        uint64_t runs = 0u;
        if (text != NULL && wf_opt_print_func_ir(&s->mod, fi, text, cap, &len))
        {
            printf("%.*s", (int)len, text);
        }
        free(text);
        for (uint32_t b = 0u; b < fn->block_count && out->pmops != NULL; b += 1u)
        {
            printf("bb%u:\n", b);
            b2x_print_ops(out, out->pmops + out->bb_pmop_off[b], out->pcerts + out->bb_pmop_off[b], out->bb_pmop_cnt[b]);
            for (uint32_t e = fn->blocks[b].succ_off; e < fn->blocks[b].succ_off + fn->blocks[b].succ_count && out->edge_mop_count != 0u; e += 1u)
            {
                printf(" to bb%u:\n", fn->succs[e]);
                b2x_print_ops(out, out->edge_mops + out->edge_mop_off[e], out->edge_certs + out->edge_mop_off[e], out->edge_mop_cnt[e]);
            }
        }
        v = b2x_run_case(s, c, BUSTER_B2X_RUN_CAP, NULL, &runs);
        printf("[exec] %s %s after %llu inputs%s%s\n", name, b2x_verdict_names[v], (unsigned long long)runs, s->pair.why[0] != '\0' ? ": " : "", s->pair.why);
        WfOptB2VerifyErr err;
        if (b2x_accepted(s, fi, &err))
        {
            printf("[exec] B2's checker accepts it\n");
        }
        else
        {
            printf("[exec] B2's checker rejects it: %s, bb%u, item %u: %s\n", err.stage, err.bb_idx, err.item_idx, err.msg);
            v = B2X_MISMATCH;
        }
    }
    if (s != NULL)
    {
        b2x_suite_close(s);
    }
    free(s);
    return v == B2X_MATCH;
}

static void b2x_report(const B2xSuite* s, const B2xCase* c, const B2xFinding* f)
{
    fprintf(stderr, "[exec] FAIL: %s %s%s%s", c->name, b2x_verdict_names[f->verdict], s->pair.why[0] != '\0' ? ": " : "", s->pair.why);
    if (!f->accepted)
    {
        fprintf(stderr, "; B2's checker rejects it: %s, bb%u, item %u: %s", f->err.stage, f->err.bb_idx, f->err.item_idx, f->err.msg);
    }
    fprintf(stderr, "\n");
}

// What the suite must not take for a match.
enum B2xControl
{
    B2X_CONTROL_REGISTER, // an operand from another register
    B2X_CONTROL_MEANING,  // an operation without a meaning
    B2X_CONTROL_OUTPUT,   // no operations
    B2X_CONTROLS,
};

// Plants each control in random function C, the first two in the entry block's first operation that reads a register.
// Whether two results that are long doubles are the same exactly when their ten bytes are. A and B differ in the exponent alone,
// and as a double both are 0. C is A with something in its padding.
static bool b2x_control_long_double(void)
{
    WfInterpVal a;
    memset(&a, 0, sizeof(a));
    a.ty = WF_IR_TY_F80;
    WfInterpVal b = a;
    a.v.u128[0] = UINT64_C(0x8000000000000000);
    a.v.u128[1] = 383u; // 2**-16000
    b.v.u128[0] = UINT64_C(0x8000000000000000);
    b.v.u128[1] = 382u;
    WfInterpVal c = a;
    c.v.u128[1] |= UINT64_C(0xA5A5A5A5A5A50000);
    WfOptInterpResult r[3];
    memset(r, 0, sizeof(r));
    wf_interp_set_result(&r[0], &a);
    wf_interp_set_result(&r[1], &b);
    wf_interp_set_result(&r[2], &c);
    const bool differ = !b2x_same_value(&r[0], &r[1]);
    const bool same = b2x_same_value(&r[0], &r[2]);
    printf("[exec]   control a long double's exponent %8u, caught %4u\n", 1u, differ && same ? 1u : 0u);
    if (!differ || !same)
    {
        fprintf(stderr, "[exec] FAIL: long doubles %s\n", differ ? "with the same ten bytes differ" : "with other exponents are the same");
    }
    return differ && same;
}

static void b2x_control(B2xSuite* s, const B2xCase* c, B2xFaultTally* tally, uint64_t* runs)
{
    const uint32_t fi = s->mod.syms[c->sym].func_idx;
    WfOptB2FuncOut* const out = &s->code.outs[fi];
    if (out->pmops != NULL)
    {
        const WfOptB2FuncOut kept = *out;
        uint32_t at = out->bb_pmop_off[0];
        while (at + 1u < out->pmop_count && (out->pcerts[at].vmop == BUSTER_WF_B2_VMOP_NONE || out->pmops[at].src0_reg >= 16u))
        {
            at += 1u;
        }
        WfOptPhysMop* const pm = &out->pmops[at];
        const WfOptPhysMop was = *pm;
        for (uint32_t k = 0u; k < B2X_CONTROLS; k += 1u)
        {
            WfOptB2VerifyErr err;
            bool planted = k != B2X_CONTROL_REGISTER;
            for (uint32_t r = 0u; r < 16u && !planted; r += 1u)
            {
                // Another register can hold the same value.
                pm->src0_reg = (uint8_t)r;
                planted = wf_b2v_allocatable((uint8_t)r) && r != was.src0_reg && !b2x_accepted(s, fi, &err);
            }
            if (k == B2X_CONTROL_MEANING)
            {
                pm->op = WF_MOP2_OP_COUNT;
            }
            else if (k == B2X_CONTROL_OUTPUT)
            {
                memset(out, 0, sizeof(*out));
            }
            const B2xFinding f = b2x_find(s, c, BUSTER_B2X_RUN_CAP, NULL, runs);
            const bool refused = planted && !(f.verdict == B2X_MATCH && f.accepted);
            tally[k].seeded += 1u;
            tally[k].rejected += refused ? 1u : 0u;
            if (!refused)
            {
                fprintf(stderr, "[exec] FAIL: %s with %s still matches\n", c->name, tally[k].name);
            }
            *out = kept;
            *pm = was;
        }
    }
}

// What became of the functions that a process ran.
typedef struct B2xTotals B2xTotals;
struct B2xTotals
{
    uint32_t counts[B2X_VERDICTS];
    uint32_t wrong;
    uint64_t runs;
    bool done;
};

#define BUSTER_B2X_WORKERS 8u

// Runs every STEP-th generated function of S from FIRST on over INPUTS inputs at most, and counts them in T. SHAPES, if not NULL, are
// two: what the functions ran, then one's.
static void b2x_run_share(B2xSuite* s, uint32_t inputs, uint32_t first, uint32_t step, WfB2iShapes* shapes, B2xTotals* t)
{
    for (uint32_t i = first; i < s->gen.count; i += step)
    {
        const B2xCase* const c = &s->gen.cases[i];
        const B2xFinding f = b2x_find(s, c, inputs, shapes, &t->runs);
        t->counts[f.verdict] += 1u;
        if (f.verdict != B2X_MATCH || !f.accepted)
        {
            t->wrong += 1u;
            if (t->wrong <= 40u)
            {
                b2x_report(s, c, &f);
            }
        }
    }
    t->done = true;
}

// How many processes share a run: one for each CPU, up to BUSTER_B2X_WORKERS.
static uint32_t b2x_workers(void)
{
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    const uint32_t allowed = sched_getaffinity(0, sizeof(cpus), &cpus) == 0 ? (uint32_t)CPU_COUNT(&cpus) : 1u;
    return allowed < BUSTER_B2X_WORKERS ? allowed : BUSTER_B2X_WORKERS;
}

// Whether process PID, which this waits for, ended without an error. *STATUS says how it ended.
static bool b2x_ended_well(pid_t pid, int* status)
{
    pid_t waited = -1;
    *status = -1;
    if (pid > 0)
    {
        do
        {
            waited = waitpid(pid, status, 0);
        } while (waited < 0 && errno == EINTR);
    }
    return waited > 0 && *status == 0;
}

// As b2x_run_share for all the functions, in a process per CPU: each function starts from the module's fresh memory, so the shares
// don't depend on each other. In one process the run took 100 s in a sanitized build (#6245), and in CI, beside other tests, most of a
// minute. False, with a message, if a process doesn't finish or a sanitizer reports something in one.
static bool b2x_run_shares(B2xSuite* s, uint32_t inputs, WfB2iShapes* shapes, B2xTotals* t)
{
    const uint32_t workers = b2x_workers();
    const size_t bytes = BUSTER_B2X_WORKERS * (sizeof(B2xTotals) + (shapes != NULL ? sizeof(WfB2iShapes) : 0u));
    B2xTotals* const shared = (B2xTotals*)mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    WfB2iShapes* const ran = shapes != NULL && shared != MAP_FAILED ? (WfB2iShapes*)(void*)(shared + BUSTER_B2X_WORKERS) : NULL;
    bool ok = shared != MAP_FAILED;
    if (!ok)
    {
        fprintf(stderr, "[exec] FAIL: no memory for the processes' counts\n");
    }
    else
    {
        pid_t pids[BUSTER_B2X_WORKERS] = { 0 };
        (void)fflush(NULL);
        for (uint32_t w = 1u; w < workers; w += 1u)
        {
            pids[w] = fork();
            if (pids[w] == 0)
            {
                b2x_run_share(s, inputs, w, workers, ran != NULL ? &ran[w] : NULL, &shared[w]);
                // With the exit handlers: LeakSanitizer looks for this process's leaks in one.
                exit(0);
            }
        }
        b2x_run_share(s, inputs, 0u, workers, ran, &shared[0]);
        s->pair.machine.shapes = NULL; // they go with SHARED
        for (uint32_t w = 0u; w < workers; w += 1u)
        {
            int status = 0;
            if ((w != 0u && !b2x_ended_well(pids[w], &status)) || !shared[w].done)
            {
                fprintf(stderr, "[exec] FAIL: process %u of %u, which runs every %uth function, ended with wait status 0x%x\n", w, workers, workers, (unsigned)status);
                ok = false;
            }
            for (uint32_t v = 0u; v < B2X_VERDICTS; v += 1u)
            {
                t->counts[v] += shared[w].counts[v];
            }
            t->wrong += shared[w].wrong;
            t->runs += shared[w].runs;
            if (ran != NULL)
            {
                b2x_add_shapes(shapes, &ran[w]);
            }
        }
        (void)munmap(shared, bytes);
    }
    return ok;
}

// Runs every generated function of S, which is made, as machine operations and as IR over INPUTS inputs at most, on every CPU, then, with
// FAULTS, the seeded faults. COVERED, if not NULL, is a module whose shapes of operation the functions must have run.
static bool b2x_run_suite(B2xSuite* s, const WfOptModule* covered, uint32_t inputs, bool faults)
{
    WfB2iShapes* const shapes = (WfB2iShapes*)calloc(1u, sizeof(WfB2iShapes));
    B2xFaults f = {
        .suite = s,
        .tally = {
            [B2X_FAULT_ADD_SUB] = { .name = "ADD for SUB, SUB for ADD" },
            [B2X_FAULT_CONDITION] = { .name = "inverted condition" },
            [B2X_FAULT_SUB_SWAP] = { .name = "swapped SUB operands" },
            [B2X_FAULT_DISP] = { .name = "displacement off by 8" },
            [B2X_FAULT_ARG_REG] = { .name = "wrong argument registers" },
            [B2X_FAULT_IMMEDIATE] = { .name = "wrong immediate" },
            [B2X_FAULT_EDGE_MOVE] = { .name = "dropped edge move" },
            [B2X_FAULT_HOME_MOVE] = { .name = "dropped home move" },
            [B2X_FAULT_WIDE_HALF] = { .name = "part of a wide move" },
            [B2X_FAULT_WIDE_RELOAD] = { .name = "dropped wide reload" },
            [B2X_FAULT_VECTOR] = { .name = "another vector operation" },
            [B2X_FAULT_VECTOR_IMMEDIATE] = { .name = "another vector immediate" },
            [B2X_FAULT_THIRD_REGISTER] = { .name = "result over an operand" },
            [B2X_FAULT_MASK_REGISTER] = { .name = "another mask register" },
            [B2X_FAULT_MASK_DROPPED] = { .name = "dropped mask" },
            [B2X_FAULT_TEST_SWAP] = { .name = "swapped test of masks" },
            [B2X_FAULT_CONSTANT] = { .name = "half of a wide constant" },
            [B2X_FAULT_LANES_OTHER] = { .name = "another mask in k7" },
            [B2X_FAULT_LANES_NONE] = { .name = "no mask moved to k7" },
            [B2X_FAULT_LANES_SWAPPED] = { .name = "swapped masks in k7" },
            [B2X_FAULT_GATHER_INDEX] = { .name = "gather over its index" },
            [B2X_FAULT_ACCESS_SCALE] = { .name = "another scale" },
            [B2X_FAULT_INDEX_SIZE] = { .name = "index of another size" },
            [B2X_FAULT_WRITTEN_OVER] = { .name = "another operand over" },
            [B2X_FAULT_OPERANDS] = { .name = "exchanged operands" },
        },
    };
    B2xFaultTally controls[B2X_CONTROLS] = {
        [B2X_CONTROL_REGISTER] = { .name = "another operand register" },
        [B2X_CONTROL_MEANING] = { .name = "an unknown operation" },
        [B2X_CONTROL_OUTPUT] = { .name = "no operations" },
    };
    const uint64_t t0 = b2x_now_ns();
    B2xTotals t = { 0 };
    const bool ok = shapes != NULL && b2x_suite_ready(s, BUSTER_WF_INTERP_VA_OBJ_BASE);
    const bool finished = ok && b2x_run_shares(s, inputs, covered != NULL ? shapes : NULL, &t);
    const uint64_t t1 = b2x_now_ns();
    if (ok)
    {
        printf("[exec] run: %u functions over %llu inputs: %u match the IR, %u differ, %u have an operation without a meaning, %u are not compiled; %u fail or are rejected by B2's checker (%.0f ms)\n",
               s->gen.count, (unsigned long long)t.runs, t.counts[B2X_MATCH], t.counts[B2X_MISMATCH], t.counts[B2X_REFUSED], t.counts[B2X_GIVEN_UP], t.wrong, (double)(t1 - t0) / 1e6);
    }
    for (uint32_t i = 0u; ok && faults && i < s->gen.count; i += 1u)
    {
        f.c = &s->gen.cases[i];
        // A random function computes values that a later row can hide, as loops do, so a fault there may change nothing. The
        // copies in a rebuilt twin can make a move superfluous.
        const bool rebuilt = f.c->of != 0u && s->mod.funcs[s->mod.syms[f.c->sym].func_idx].home_count == 0u;
        if (f.c->inputs != B2X_RANDOM && f.c->inputs != B2X_LOOP && !rebuilt && f.c->beside == 0u)
        {
            b2x_fault_func(&f);
        }
        if (f.c->inputs == B2X_RANDOM && f.c->of == 0u && f.c->beside == 0u)
        {
            b2x_control(s, f.c, controls, &f.runs);
        }
    }
    bool seen = true;
    for (uint32_t k = 0u; ok && faults && k < B2X_FAULT_COUNT; k += 1u)
    {
        printf("[exec]   seeded %-26s %6u, seen %6u\n", f.tally[k].name, f.tally[k].seeded, f.tally[k].rejected);
        seen = seen && f.tally[k].seeded != 0u && f.tally[k].seeded == f.tally[k].rejected;
    }
    for (uint32_t k = 0u; ok && faults && k < B2X_CONTROLS; k += 1u)
    {
        printf("[exec]   control %-25s %6u, caught %4u\n", controls[k].name, controls[k].seeded, controls[k].rejected);
        seen = seen && controls[k].seeded != 0u && controls[k].seeded == controls[k].rejected;
    }
    seen = (!ok || !faults || b2x_control_long_double()) && seen;
    if (ok && faults)
    {
        printf("[exec] faults: %llu runs (%.0f ms)\n", (unsigned long long)f.runs, (double)(b2x_now_ns() - t1) / 1e6);
    }
    const bool covers = !ok || covered == NULL || b2x_covers(shapes, covered);
    if (ok && t.counts[B2X_MATCH] != s->gen.count)
    {
        fprintf(stderr, "[exec] FAIL: %u of %u functions match\n", t.counts[B2X_MATCH], s->gen.count);
    }
    free(shapes);
    return ok && finished && t.wrong == 0u && t.counts[B2X_MATCH] == s->gen.count && seen && covers;
}
