// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs the generated functions of wf_opt_b2_test --exec as native code (#6125). Each goes through K-Emit and the encoder as
// well, is called with the inputs that the interpreters get, and has to do what the IR says: the same result, the same output
// and the same globals, with every register back that a call keeps. wf_opt_b2_test.c includes this file.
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
#pragma once

#include <cpuid.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <buster/compiler/c_wavefront_opt_enc.c>
#include <buster/compiler/c_wavefront_opt_emit.c>

#define BUSTER_B2N_PAGE UINT32_C(4096)
#define BUSTER_B2N_TEXT_CAP (UINT32_C(16) << 20)
#define BUSTER_B2N_CONST_CAP (UINT32_C(2) << 20)
#define BUSTER_B2N_STACK_CAP (UINT32_C(1) << 20)
#define BUSTER_B2N_GLOBAL_CAP (UINT32_C(1) << 20)
#define BUSTER_B2N_CONSTS_AT BUSTER_B2N_TEXT_CAP
#define BUSTER_B2N_STACK_AT (BUSTER_B2N_CONSTS_AT + BUSTER_B2N_CONST_CAP + BUSTER_B2N_PAGE)
#define BUSTER_B2N_GLOBALS_AT (BUSTER_B2N_STACK_AT + BUSTER_B2N_STACK_CAP + BUSTER_B2N_PAGE)
#define BUSTER_B2N_BLOCK (BUSTER_B2N_GLOBALS_AT + BUSTER_B2N_GLOBAL_CAP)
#define BUSTER_B2N_WAY_BYTES 32u
#define BUSTER_B2N_OP_CAP (UINT32_C(1) << 18)
#define BUSTER_B2N_RELOC_CAP (UINT32_C(1) << 18)
#define BUSTER_B2N_SECONDS 2   // of processor time for one function, which takes milliseconds: a wrong branch may never end
#define BUSTER_B2N_CRASHES 8u  // after so many a run stops: they cost seconds, and say the same
#define BUSTER_B2N_DIRTY 4096u // bytes under the stack pointer that hold garbage at a call
#define BUSTER_B2N_TARGETS 2u

// What no type says: the bits above a narrow argument, and the registers that hold none.
#define BUSTER_B2N_GARBAGE UINT64_C(0xA5A5A5A5A5A5A5A5)
#define BUSTER_B2N_MXCSR UINT32_C(0x1F80)
#define BUSTER_B2N_X87_CONTROL UINT16_C(0x037F)
#define BUSTER_B2N_NO_SHA "SHA instructions, which this processor lacks"

// ---------------------------------------------------------------------------
// 1. A call, and the ways out
// ---------------------------------------------------------------------------

// The registers at a call and what is in them after it, where b2n_enter has the offsets.
typedef struct B2nCall B2nCall;
struct B2nCall
{
    uint64_t gpr[16]; // by the register's number; rsp's is below
    uint8_t xmm[16][16];
    uint64_t target;
    uint64_t rsp;
    uint8_t st0[16];
    uint64_t wants_st0;
    uint8_t x87[32]; // fnstenv's 28 bytes, once st0 is off the stack
    uint32_t mxcsr;
    uint32_t pad;
    uint64_t flags;
    uint64_t own_rsp;
};
_Static_assert(offsetof(B2nCall, xmm) == 128u && offsetof(B2nCall, target) == 384u && offsetof(B2nCall, rsp) == 392u && offsetof(B2nCall, st0) == 400u &&
                   offsetof(B2nCall, wants_st0) == 416u && offsetof(B2nCall, x87) == 424u && offsetof(B2nCall, mxcsr) == 456u &&
                   offsetof(B2nCall, flags) == 464u && offsetof(B2nCall, own_rsp) == 472u,
               "b2n_enter's offsets");

__attribute__((used)) static B2nCall* b2n_current; // the call that b2n_enter is in
__attribute__((used)) static uint64_t b2n_back;    // where b2n_outside goes back to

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
            "movq %rsp, 472(%rdi)\n"
            ".irp k,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
            "movups 128+16*\\k(%rdi), %xmm\\k\n"
            ".endr\n"
            "ldmxcsr 456(%rdi)\n"
            "movq 392(%rdi), %rsp\n"
            "movq 0(%rdi), %rax\n"
            "movq 8(%rdi), %rcx\n"
            "movq 16(%rdi), %rdx\n"
            "movq 24(%rdi), %rbx\n"
            "movq 40(%rdi), %rbp\n"
            "movq 48(%rdi), %rsi\n"
            "movq 384(%rdi), %r11\n"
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
            "movq %rsp, 392(%r11)\n"
            ".irp k,12,13,14,15\n"
            "movq %r\\k, 8*\\k(%r11)\n"
            ".endr\n"
            "movups %xmm0, 128(%r11)\n"
            "movups %xmm1, 144(%r11)\n"
            "movq 472(%r11), %rsp\n"
            "pushfq\n"
            "popq 464(%r11)\n"
            "cld\n"
            "stmxcsr 456(%r11)\n"
            "cmpq $0, 416(%r11)\n"
            "je 1f\n"
            "fstpt 400(%r11)\n"
            "1:\n"
            "fnstenv 424(%r11)\n"
            "fninit\n"
            "popq %r15\n"
            "popq %r14\n"
            "popq %r13\n"
            "popq %r12\n"
            "popq %rbp\n"
            "popq %rbx\n"
            "retq\n");
}

// Calls r11, whose arguments in memory stay where they are, since its return address takes the place of the one here. Then it
// fills what a call may change and returns nothing in: all but rax, rdx, xmm0 and xmm1.
__attribute__((naked, noinline, used)) static void b2n_outside(void)
{
    __asm__("popq b2n_back(%rip)\n"
            "callq *%r11\n"
            "movabsq $0x5A5A5A5A5A5A5A5A, %rcx\n"
            "movq %rcx, %rsi\n"
            "movq %rcx, %rdi\n"
            ".irp k,8,9,10,11\n"
            "movq %rcx, %r\\k\n"
            ".endr\n"
            "vpbroadcastq %rcx, %zmm2\n"
            ".irp k,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
            "vmovdqa64 %zmm2, %zmm\\k\n"
            ".endr\n"
            ".irp k,0,1,2,3,4,5,6,7\n"
            "kmovq %rcx, %k\\k\n"
            ".endr\n"
            "pushq b2n_back(%rip)\n"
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
#define BUSTER_B2N_WAY(name) (uintptr_t)(void*)b2n_##name
enum B2nWay
{
    B2N_WAY_PRINTF = WF_EMIT_FN_COUNT,
    B2N_WAY_STRLEN,
    B2N_WAYS,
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
    };
    return ways[k];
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
};

typedef struct B2nFunc B2nFunc;
struct B2nFunc
{
    const char* refused; // why there is no code, or NULL
    uint32_t at;         // in the block
    uint32_t bytes;
    uint32_t consts_at;
    bool same;           // the code for the target before this one is the same
    bool is_signed;      // a result narrower than 32 bits is extended with its sign
};

typedef struct B2nNative B2nNative;
struct B2nNative
{
    B2xSuite suite;
    uint8_t* block;
    B2nShared* shared;
    B2nFunc* funcs[BUSTER_B2N_TARGETS]; // one a function of the module
    B2nReloc* relocs;
    WfOptIrArena enc_arena;
    WfOptEncWork enc;
    uint32_t reloc_count;
    uint32_t text_used;
    uint32_t consts_used;
};

// A mistake to plant in a function's code, to see that a run finds it.
enum B2nPlant
{
    B2N_PLANT_NONE,
    B2N_PLANT_OPERATION, // a SUB for an ADD
    B2N_PLANT_REGISTER,  // rbx doesn't come back
    B2N_PLANT_BESIDE,    // a store right behind a global
    B2N_PLANT_PAGE,      // a store to the page behind it
    B2N_PLANTS,
};

static bool b2n_store_to_global(const WfOptPhysMop* m)
{
    return m->op == WF_MOP2_STORE && (m->flags & (BUSTER_WF_PMOP_F_MEM_RIP | BUSTER_WF_PMOP_F_MEM_FRAME)) == BUSTER_WF_PMOP_F_MEM_RIP && (uint32_t)m->imm32 < BUSTER_WF_EMIT_SYM_GOTTPOFF;
}

// Whether FN has an instruction that this processor lacks. All others are in host_isa.h's set, without which the test itself
// doesn't start.
static bool b2n_lacks_sha(const WfOptFunc* fn)
{
    uint32_t eax = 0u;
    uint32_t ebx = 0u;
    uint32_t ecx = 0u;
    uint32_t edx = 0u;
    const bool has = __get_cpuid_count(7u, 0u, &eax, &ebx, &ecx, &edx) != 0 && (ebx & bit_SHA) != 0u;
    bool uses = false;
    for (uint32_t i = 0u; i < fn->inst_count && !has && !uses; i += 1u)
    {
        const uint32_t what = wf_ir_aux_lo(fn->aux[i].imm_u64) & 0xFFu;
        uses = (fn->insts[i].op == WF_IR_OP_VEC_BIN && what >= WF_VEC_SHA1NEXTE && what <= WF_VEC_SHA256MSG2) || (fn->insts[i].op == WF_IR_OP_X86_SYS && what == WF_X86_SHA256RNDS2);
    }
    return uses;
}

// Another op like op AT before it, which the caller changes. The emitter's buffer has room for four more than it uses.
static void b2n_insert(WfOptEmitOut* emit, uint32_t at)
{
    memmove(emit->ops + at + 1u, emit->ops + at, (size_t)(emit->op_count - at) * sizeof(*emit->ops));
    emit->op_count += 1u;
    for (uint32_t k = 0u; k < emit->label_count; k += 1u)
    {
        emit->label_op[k] += emit->label_op[k] > at ? 1u : 0u;
    }
}

// Plants PLANT at the first op of EMIT that it fits. False if there is none.
static bool b2n_plant(const B2nNative* n, WfOptEmitOut* emit, enum B2nPlant plant)
{
    bool planted = plant == B2N_PLANT_NONE;
    for (uint32_t i = 0u; i < emit->op_count && !planted; i += 1u)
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

// Function FI for TARGET through B2, K-Emit and the encoder to the block's end, with PLANT in it, and its relocations to the
// list. Returns why it has no code, or NULL.
static const char* b2n_compile(B2nNative* n, uint32_t target, uint32_t fi, enum B2nPlant plant)
{
    static const uint32_t isas[BUSTER_B2N_TARGETS] = { BUSTER_WF_B2_ISA_ALL, 0u };
    B2xSuite* const s = &n->suite;
    WfOptB2Work* const work = &s->code.work;
    B2nFunc* const f = &n->funcs[target][fi];
    WfOptB2FuncOut b2;
    WfOptEmitOut emit;
    const char* why = NULL;
    memset(&b2, 0, sizeof(b2));
    memset(&emit, 0, sizeof(emit));
    memset(f, 0, sizeof(*f));
    n->text_used = (n->text_used + 15u) & ~15u;
    work->isa = isas[target];
    // Without certificates, as the compiler runs it.
    if (b2n_lacks_sha(&s->mod.funcs[fi]))
    {
        why = BUSTER_B2N_NO_SHA;
    }
    else if (!wf_b2_soa_run_func(work, &s->code.soa.funcs[fi], fi, WF_B2_K_ALL, false, &b2))
    {
        why = "B2 gives up on it";
    }
    else if (!wf_opt_emit_func(&work->arena, &s->mod, &s->mod.funcs[fi], &b2, work->isa, false, &emit))
    {
        why = emit.refused;
    }
    else if (!b2n_plant(n, &emit, plant))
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
            .isa = UINT64_MAX, // the test itself needs AVX-512 (host_isa.h)
        };
        const bool room = relocs != NULL && label_off != NULL && n->consts_used + const_bytes <= BUSTER_B2N_CONST_CAP;
        const WfOptEncResult r = room ? wf_opt_enc_job(&job, &n->enc) : (WfOptEncResult){ .status = WF_ENC_ERR_OUT_CAP };
        if (r.status != WF_ENC_OK || n->reloc_count + r.reloc_count > BUSTER_B2N_RELOC_CAP)
        {
            why = r.status == WF_ENC_ERR_OP ? "an op has no encoding" : "the block is full";
        }
        else
        {
            wf_opt_emit_tables(&emit, label_off, n->block + n->text_used);
            memcpy(n->block + BUSTER_B2N_CONSTS_AT + n->consts_used, emit.consts, const_bytes);
            f->at = n->text_used;
            f->bytes = r.bytes;
            f->consts_at = BUSTER_B2N_CONSTS_AT + n->consts_used;
            f->is_signed = b2n_returns_signed(&s->mod.funcs[fi]);
            for (uint32_t k = 0u; k < r.reloc_count; k += 1u)
            {
                n->relocs[n->reloc_count] = (B2nReloc){ .target = target, .func = fi, .at = relocs[k].offset, .sym = relocs[k].sym_idx, .addend = relocs[k].addend };
                n->reloc_count += 1u;
            }
            n->text_used += r.bytes;
            n->consts_used += const_bytes;
        }
    }
    f->refused = why;
    return why;
}

// The function of the module that relocation R names, or UINT32_MAX.
static uint32_t b2n_callee(const B2nNative* n, const B2nReloc* r)
{
    const WfOptModule* const mod = &n->suite.mod;
    return r->sym < mod->sym_count && mod->syms[r->sym].kind == WF_IR_SYM_FUNC_DEF ? mod->syms[r->sym].func_idx : UINT32_MAX;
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
    else if (callee != UINT32_MAX)
    {
        at = (uint64_t)(uintptr_t)n->block + n->funcs[r->target][callee].at;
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
            const int64_t distance = (int64_t)(to + (uint64_t)(int64_t)r->addend - ((uint64_t)(uintptr_t)n->block + r->at));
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

// The block, the module and its globals, and every function's code.
static bool b2n_open(B2nNative* n)
{
    memset(n, 0, sizeof(*n));
    void* const block = mmap(NULL, BUSTER_B2N_BLOCK, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    void* const shared = mmap(NULL, sizeof(B2nShared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    n->block = block != MAP_FAILED ? (uint8_t*)block : NULL;
    n->shared = shared != MAP_FAILED ? (B2nShared*)shared : NULL;
    bool ok = n->block != NULL && n->shared != NULL && b2n_protect(n, true) &&
              mprotect(n->block + BUSTER_B2N_CONSTS_AT, BUSTER_B2N_CONST_CAP, PROT_READ | PROT_WRITE) == 0 &&
              mprotect(n->block + BUSTER_B2N_STACK_AT, BUSTER_B2N_STACK_CAP, PROT_READ | PROT_WRITE) == 0;
    ok = ok && b2x_suite_open(&n->suite, (uint64_t)(uintptr_t)n->block + BUSTER_B2N_GLOBALS_AT);
    n->relocs = (B2nReloc*)malloc((size_t)BUSTER_B2N_RELOC_CAP * sizeof(B2nReloc));
    for (uint32_t t = 0u; t < BUSTER_B2N_TARGETS; t += 1u)
    {
        n->funcs[t] = (B2nFunc*)calloc((size_t)n->suite.mod.func_count + 1u, sizeof(B2nFunc));
        ok = ok && n->funcs[t] != NULL;
    }
    ok = ok && n->relocs != NULL && wf_opt_ir_arena_init(&n->enc_arena, (size_t)BUSTER_B2N_OP_CAP * 72u + ((size_t)1u << 20)) &&
         wf_opt_enc_work_init(&n->enc, &n->enc_arena, BUSTER_B2N_OP_CAP);
    for (uint32_t i = 0u; i < n->suite.globals && ok; i += 1u)
    {
        const WfInterpObj* const o = &n->suite.fresh.objs[i];
        void* const at = (void*)(uintptr_t)o->page_base;
        ok = o->page_base + o->mapped_bytes < (uint64_t)(uintptr_t)n->block + BUSTER_B2N_BLOCK && mprotect(at, o->mapped_bytes, PROT_READ | PROT_WRITE) == 0;
        if (ok)
        {
            memcpy(at, o->data, o->mapped_bytes);
            ok = o->readonly == 0u || mprotect(at, o->mapped_bytes, PROT_READ) == 0;
        }
    }
    if (ok)
    {
        for (uint32_t k = 0u; k < B2N_WAYS; k += 1u)
        {
            // movabs r11, the function; movabs r10, b2n_outside; jmp r10
            uint8_t* const at = n->block + k * BUSTER_B2N_WAY_BYTES;
            const uint64_t to = b2n_way(k);
            const uint64_t through = (uint64_t)(uintptr_t)(void*)b2n_outside;
            const uint8_t bytes[23] = { [0] = 0x49u, [1] = 0xBBu, [10] = 0x49u, [11] = 0xBAu, [20] = 0x41u, [21] = 0xFFu, [22] = 0xE2u };
            memcpy(at, bytes, sizeof(bytes));
            memcpy(at + 2u, &to, 8u);
            memcpy(at + 12u, &through, 8u);
        }
        n->text_used = B2N_WAYS * BUSTER_B2N_WAY_BYTES;
        for (uint32_t fi = 0u; fi < n->suite.mod.func_count; fi += 1u)
        {
            const B2nFunc* before = NULL;
            for (uint32_t t = 0u; t < BUSTER_B2N_TARGETS; t += 1u)
            {
                (void)b2n_compile(n, t, fi, B2N_PLANT_NONE);
                B2nFunc* const f = &n->funcs[t][fi];
                f->same = before != NULL && f->bytes == before->bytes && memcmp(n->block + f->at, n->block + before->at, f->bytes) == 0;
                before = f;
            }
        }
        // A function that names one without code has none either.
        for (bool changed = true; changed;)
        {
            changed = false;
            for (uint32_t k = 0u; k < n->reloc_count; k += 1u)
            {
                const uint32_t callee = b2n_callee(n, &n->relocs[k]);
                B2nFunc* const funcs = n->funcs[n->relocs[k].target];
                if (callee != UINT32_MAX && funcs[callee].refused != NULL && funcs[n->relocs[k].func].refused == NULL)
                {
                    funcs[n->relocs[k].func].refused = "a call to one of the others";
                    changed = true;
                }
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
    for (uint32_t t = 0u; t < BUSTER_B2N_TARGETS; t += 1u)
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
    uint8_t memory[16u * BUSTER_B2X_ARG_CAP];
    WfB2iAbi at = { 0u, 0u, 0u };
    memset(memory, (int)(uint8_t)BUSTER_B2N_GARBAGE, sizeof(memory));
    memset(call, (int)(uint8_t)BUSTER_B2N_GARBAGE, sizeof(*call));
    for (uint32_t k = 0u; k < argc; k += 1u)
    {
        const WfB2iSpot s = wf_b2i_next_arg(&at, args[k].ty, WF_IR_ABI_NONE, 0u);
        const uint32_t bytes = wf_ir_type_bytes(args[k].ty);
        const __uint128_t garbage = (__uint128_t)BUSTER_B2N_GARBAGE << 64 | BUSTER_B2N_GARBAGE;
        const __uint128_t mask = wf_b2i_mask(bytes);
        const __uint128_t bits = (wf_b2i_untyped(&n->suite.pair.machine, &args[k]).v & mask) | (garbage & ~mask);
        if (!s.in_regs)
        {
            memcpy(memory + s.stack, &bits, bytes <= 8u ? 8u : 16u);
        }
        else if (s.reg[0] >= BUSTER_WF_B2_XMM_BASE)
        {
            memcpy(call->xmm[s.reg[0] - BUSTER_WF_B2_XMM_BASE], &bits, 16u);
        }
        else
        {
            call->gpr[s.reg[0]] = (uint64_t)bits;
            call->gpr[s.reg[1] != BUSTER_WF_B2_REG_NONE ? s.reg[1] : s.reg[0]] = (uint64_t)(s.reg[1] != BUSTER_WF_B2_REG_NONE ? bits >> 64 : bits);
        }
        n->shared->args[k] = bits & mask;
    }
    n->shared->argc = argc;
    const uint32_t room = (at.stack + 15u) & ~15u;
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
    b2n_enter(&call);
    if (b2n_kept(p, &before, &call))
    {
        WfB2iVal value = wf_b2i_const(call.gpr[BUSTER_WF_B2_GPR_RAX]);
        value.v |= ty == WF_IR_TY_I128 ? (__uint128_t)call.gpr[BUSTER_WF_B2_GPR_RDX] << 64 : 0u;
        if (ty == WF_IR_TY_F80 || wf_b2i_is_sse(ty))
        {
            memcpy(&value.v, ty == WF_IR_TY_F80 ? call.st0 : call.xmm[0], 16u);
        }
        const WfInterpVal typed = wf_b2i_typed(&p->machine, value, ty);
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
    return n->suite.mod.syms[b2x_symbol(&n->suite, n->suite.gen.cases[at].name)].func_idx;
}

static const char* b2n_target_name(uint32_t target)
{
    return target == 0u ? "native code" : "native code for baseline x86-64";
}

// The child: runs the cases from FIRST to before LAST that have code, and never returns.
static void b2n_child(B2nNative* n, uint32_t first, uint32_t last, uint32_t cap, bool quiet)
{
    static const int fatal[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGPROF, SIGABRT };
    const struct itimerval limit = { .it_value = { .tv_sec = BUSTER_B2N_SECONDS } };
    for (uint32_t k = 0u; k < sizeof(fatal) / sizeof(fatal[0]); k += 1u)
    {
        // A sanitizer has handlers of its own, which would end the process without the signal.
        (void)signal(fatal[k], SIG_DFL);
    }
    b2n_printing = &n->suite.pair.machine.st;
    for (uint32_t i = first; i < last; i += 1u)
    {
        const uint32_t fi = b2n_func_of(n, i);
        enum B2nVerdict v = B2N_MATCHES;
        n->shared->at = i;
        for (uint32_t t = 0u; t < BUSTER_B2N_TARGETS && v == B2N_MATCHES; t += 1u)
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

// Runs the cases from FIRST to before LAST in a child, and in another one behind each that ends it. How many of each verdict
// there are is in n->shared.
static void b2n_run(B2nNative* n, uint32_t first, uint32_t last, uint32_t cap, bool quiet)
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
            b2n_child(n, from, last, cap, quiet);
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
            from = waited ? at + 1u : last;
        }
    }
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
    { "a switch on an index narrower than 32 bits", 3u }, // one, and its twins
};
#define BUSTER_B2N_REFUSALS ((uint32_t)(sizeof(b2n_refusals) / sizeof(b2n_refusals[0])))

// Whether the functions without code are those that b2n_refusals counts, and prints them.
static bool b2n_check_refusals(const B2nNative* n)
{
    bool ok = true;
    for (uint32_t t = 0u; t < BUSTER_B2N_TARGETS; t += 1u)
    {
        uint32_t counts[BUSTER_B2N_REFUSALS] = { 0u };
        uint32_t others = 0u;
        uint32_t sha = 0u;
        for (uint32_t fi = 0u; fi < n->suite.mod.func_count; fi += 1u)
        {
            const char* const why = n->funcs[t][fi].refused;
            const bool lacks = why != NULL && strcmp(why, BUSTER_B2N_NO_SHA) == 0;
            bool known = why == NULL || lacks;
            for (uint32_t k = 0u; k < BUSTER_B2N_REFUSALS && !known; k += 1u)
            {
                known = strcmp(why, b2n_refusals[k].why) == 0;
                counts[k] += known ? 1u : 0u;
            }
            sha += lacks ? 1u : 0u;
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
        for (uint32_t fi = 0u; fi < n->suite.mod.func_count && !same; fi += 1u)
        {
            if (n->funcs[t][fi].refused != NULL)
            {
                fprintf(stderr, "[exec] FAIL: other functions than b2n_refusals counts have no %s: %s: %s\n", b2n_target_name(t),
                        wf_opt_mod_sym_name(&n->suite.mod, n->suite.mod.funcs[fi].sym_id), n->funcs[t][fi].refused);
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

// Plants each kind of mistake in functions all over the suite, one at a time, and runs them. Each must be found, and as what it
// is.
static bool b2n_faults(B2nNative* n, uint32_t inputs)
{
    static const char* const names[B2N_PLANTS] = {
        [B2N_PLANT_OPERATION] = "SUB for ADD",
        [B2N_PLANT_REGISTER] = "rbx not put back",
        [B2N_PLANT_BESIDE] = "a store right behind a global",
        [B2N_PLANT_PAGE] = "a store to the page behind it",
    };
    static const enum B2nVerdict wanted[B2N_PLANTS] = {
        [B2N_PLANT_OPERATION] = B2N_DIFFERS,
        [B2N_PLANT_REGISTER] = B2N_REGISTERS,
        [B2N_PLANT_BESIDE] = B2N_OUTSIDE,
        [B2N_PLANT_PAGE] = B2N_CRASHES,
    };
    bool ok = true;
    for (uint32_t plant = B2N_PLANT_NONE + 1u; plant < B2N_PLANTS; plant += 1u)
    {
        uint32_t planted = 0u;
        uint32_t seen = 0u;
        // A step that has no factor in common with the number of cases reaches all of them.
        for (uint32_t k = 0u; k < n->suite.gen.count && planted < BUSTER_B2N_PLANTED; k += 1u)
        {
            const uint32_t i = (uint32_t)(((uint64_t)k * 1009u + plant) % n->suite.gen.count);
            const uint32_t fi = b2n_func_of(n, i);
            const B2nFunc was = n->funcs[0][fi];
            const uint32_t text_used = n->text_used;
            const uint32_t consts_used = n->consts_used;
            const uint32_t reloc_count = n->reloc_count;
            const bool shows = plant != B2N_PLANT_OPERATION || b2n_shows_operations(&n->suite.gen.cases[i], &n->suite.mod.funcs[fi]);
            if (was.refused == NULL && shows && b2n_protect(n, true))
            {
                if (b2n_compile(n, 0u, fi, (enum B2nPlant)plant) == NULL && b2n_link(n, reloc_count) && b2n_protect(n, false))
                {
                    planted += 1u;
                    b2n_run(n, i, i + 1u, inputs, true);
                    if (n->shared->counts[wanted[plant]] == 1u)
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
        ok = ok && planted == BUSTER_B2N_PLANTED && seen == planted;
    }
    return ok;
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
        b2n_run(n, at[0], at[0] + 1u, inputs, true);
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

// Every generated function as native code over INPUTS inputs at most and, with FAULTS, with mistakes in some.
static bool b2n_run_suite(uint32_t inputs, bool faults)
{
    B2nNative* const n = (B2nNative*)calloc(1u, sizeof(B2nNative));
    const uint64_t t0 = b2x_now_ns();
    bool ok = n != NULL && b2n_open(n);
    if (ok)
    {
        const uint64_t t1 = b2x_now_ns();
        uint32_t twice = 0u;
        for (uint32_t i = 0u; i < n->suite.gen.count; i += 1u)
        {
            const B2nFunc* const f = &n->funcs[1][b2n_func_of(n, i)];
            twice += f->refused == NULL && !f->same ? 1u : 0u;
        }
        b2n_run(n, 0u, n->suite.gen.count, inputs, false);
        const uint32_t* const counts = n->shared->counts;
        printf("[exec] native: %u functions, %u of them also for baseline x86-64, over %llu inputs: %u match the IR, %u differ, %u lose a register or a mode, %u write beside a global, %u crash (%.0f ms, and %.0f ms to compile)\n",
               n->suite.gen.count, twice, (unsigned long long)n->shared->runs, counts[B2N_MATCHES], counts[B2N_DIFFERS], counts[B2N_REGISTERS], counts[B2N_OUTSIDE], counts[B2N_CRASHES],
               (double)(b2x_now_ns() - t1) / 1e6, (double)(t1 - t0) / 1e6);
        ok = counts[B2N_MATCHES] != 0u && counts[B2N_DIFFERS] + counts[B2N_REGISTERS] + counts[B2N_OUTSIDE] + counts[B2N_CRASHES] == 0u;
        ok = b2n_check_refusals(n) && ok;
        ok = (!faults || b2n_faults(n, inputs)) && ok;
        ok = (!faults || b2n_fault_exponent(n, inputs)) && ok;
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
    bool ok = n != NULL && b2n_open(n);
    for (uint32_t i = 0u; ok && i < n->suite.gen.count; i += 1u)
    {
        if (strcmp(n->suite.gen.cases[i].name, name) == 0)
        {
            for (uint32_t t = 0u; t < BUSTER_B2N_TARGETS; t += 1u)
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
            b2n_run(n, i, i + 1u, BUSTER_B2X_RUN_CAP, false);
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
