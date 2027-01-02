// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path K-Emit (#5829, #5520 M2); compiler/opt/x86_64/emit.h has its place and its contract.
//
// One table counts the space expansions need and marks where a run of plain ops ends. K-Emit copies up to four plain
// ops at a time, adjusting frame displacements, then expands the marked op.
#pragma once

#include <buster/isa.h>
#include <string.h>

#include <buster/compiler/opt/x86_64/emit.h>

#define BUSTER_WF_EMIT_NONE BUSTER_WF_B2_REG_NONE
#define BUSTER_WF_EMIT_RAX BUSTER_WF_B2_GPR_RAX
#define BUSTER_WF_EMIT_RSP BUSTER_WF_B2_GPR_RSP
#define BUSTER_WF_EMIT_RBP BUSTER_WF_B2_GPR_RBP

#if defined(__clang__) && defined(__x86_64__) && defined(__ELF__)
#define BUSTER_WF_EMIT_PROMO_COLD __attribute__((noinline, cold, minsize, aligned(16), section(".wf_opt_agg")))
#else
#define BUSTER_WF_EMIT_PROMO_COLD __attribute__((noinline, cold))
#endif

// Ops one expansion may add, at most, besides a switch's.
#define BUSTER_WF_EMIT_EXPANSION 96u

// Where System V passes each parameter: its first and second registers, or the stack at [rbp + stack].
typedef struct WfEmitPlaces WfEmitPlaces;
struct WfEmitPlaces
{
    uint8_t reg[BUSTER_WF_IR_MAX_ARGS][2];
    uint8_t cls[BUSTER_WF_IR_MAX_ARGS];
    int32_t stack[BUSTER_WF_IR_MAX_ARGS];
    uint32_t gprs;
    uint32_t xmms;
    int32_t end; // the first argument past the named ones
    bool wide;   // one is in more than 16 bytes of a vector register
};

typedef struct WfEmitStub WfEmitStub;
struct WfEmitStub
{
    uint32_t label;
    uint32_t edge;
};

typedef struct WfEmit WfEmit;
struct WfEmit
{
    const WfOptModule* mod;
    const WfOptFunc* fn;
    const WfOptB2FuncOut* b2;
    WfOptEmitOut* out;
    WfOptPhysMop* ops;
    uint32_t* block_label;  // where a block's address leads: the block, or the stub of the computed goto's edge to it
    WfEmitStub* stubs;
    uint32_t op_count;
    uint32_t placed_at; // where the last label is
    uint32_t* br_ops;       // op indices of emitted JMP and JCC ops, strictly ascending
    uint32_t br_count;
    uint32_t br_cap;
    uint32_t jmp_count;
    bool br_overflow;
    bool has_lea_label;
    uint32_t op_cap;
    uint32_t label_count;
    uint32_t label_cap;
    uint32_t const_cap;
    uint32_t stub_count;
    uint32_t next_label;    // the block laid out next, UINT32_MAX after the last
    uint32_t cur_bb;
    int32_t bias;           // bytes between rbp and B2's frame
    uint32_t scratch;       // K-Emit's 32 bytes lie at [rbp - scratch]
    uint32_t hidden_at;     // the address of the caller's object for the return value, at [rbp - hidden_at]
    uint32_t save;          // a variadic function's register save area, at [rbp - save]
    uint32_t pairs;         // where __int128 parameters pass through, at [rbp - pairs + 16 k]
    uint32_t frame;         // all of these and B2's frame
    WfEmitPlaces places;    // where the parameters are
    bool hidden;            // the return value goes through hidden_at
    bool variadic;          // the function reads its variable arguments
    bool check_each;        // wide values and masks need even moves and spill slots examined one by one
    uint32_t outgoing;      // bytes of stack arguments at rsp
    uint32_t stack_align;   // what rsp is a multiple of: 16, or more for a stack argument or a wide spill slot
    uint32_t callee_mask;
    uint32_t pushes;        // the callee-saved registers the prologue pushes
    uint32_t isa;
    uint32_t raw_regs;      // registers that RAW ops name, whose fields don't
    int32_t slots_at;       // B2's wide spill slots lie from [slots_base + slots_at] on
    uint8_t slots_base;     // rsp, or rbp in a function whose alloca moves that
    uint8_t callee;         // the register the next indirect call goes through, when not its own
    uint8_t free_vector;    // a vector register that takes no parameter: xmm15, or xmm16 where there is one
    bool dirty;             // something writes more than 16 bytes to one of xmm0 to xmm15, so calls and returns need a vzeroupper
    bool passes_wide;       // the next call has more than 16 bytes of an argument in a register, and so must not have one
    const char* refused;
    WfOptIrArena* arena;
    uint32_t eh_cap;
    uint32_t br_inline[32];
};

#define BUSTER_WF_KE_BR_INLINE 32

static void wf_ke_refuse(WfEmit* e, const char* why)
{
    e->refused = e->refused == NULL ? why : e->refused;
}

// The type of value V, a row or a home.
static uint8_t wf_ke_type(const WfOptFunc* fn, uint32_t v)
{
    return v < fn->inst_count ? fn->insts[v].ty : v - fn->inst_count < fn->home_count ? fn->home_tys[v - fn->inst_count] : (uint8_t)WF_IR_TY_VOID;
}

// ---------------------------------------------------------------------------
// Ops
// ---------------------------------------------------------------------------

static void wf_ke_push(WfEmit* e, WfOptPhysMop m)
{
    if (e->op_count < e->op_cap)
    {
        e->ops[e->op_count] = m;
        e->op_count += 1u;
    }
    else
    {
        wf_ke_refuse(e, "the op buffer is full");
    }
}

static WfOptPhysMop wf_ke_mop(uint8_t op, uint8_t width, uint8_t dst, uint8_t src0, uint8_t src1)
{
    const WfOptPhysMop m = { op, width, 0u, 0u, dst, src0, src1, BUSTER_WF_EMIT_NONE, 0, 0 };
    return m;
}

// dst = src0 OP src1, or one of the forms that leave some of them out.
static void wf_ke_rr(WfEmit* e, uint8_t op, uint8_t width, uint8_t dst, uint8_t src0, uint8_t src1)
{
    wf_ke_push(e, wf_ke_mop(op, width, dst, src0, src1));
}

// REG = REG OP IMM.
static void wf_ke_ri(WfEmit* e, uint8_t op, uint8_t width, uint8_t reg, int32_t imm)
{
    WfOptPhysMop m = wf_ke_mop(op, width, reg, reg, BUSTER_WF_EMIT_NONE);
    m.flags = BUSTER_WF_PMOP_F_HAS_IMM;
    m.disp = imm;
    wf_ke_push(e, m);
}

// rsp just moved down by a multiple of 16: on to the next address that the stack arguments and wide spill slots can start at.
static void wf_ke_align_stack(WfEmit* e)
{
    if (e->stack_align > 16u)
    {
        wf_ke_ri(e, WF_MOP2_AND_RI, 8u, BUSTER_WF_EMIT_RSP, -(int32_t)e->stack_align);
    }
}

// The vector instruction VI on WIDTH bytes (compiler/opt/x86_64/mop_vec.h). The encoder picks its shortest form that the
// target has.
static void wf_ke_vector(WfEmit* e, uint32_t vi, uint8_t width, uint8_t dst, uint8_t src0, uint8_t src1)
{
    WfOptPhysMop m = wf_ke_mop(wf_vi_op(vi), width, dst, src0, src1);
    m.cc_scale = wf_vi_cs(vi);
    wf_ke_push(e, m);
}

// Before a call or a return in a function that may have left something in an upper half: code that knows only the low 16 bytes
// would wait for it, or carry it along. Nothing but the low halves lives on here.
static void wf_ke_clean_uppers(WfEmit* e, bool needed)
{
    if (e->dirty && needed)
    {
        wf_ke_vector(e, WF_VI_ZEROUPPER, 16u, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    }
}

static void wf_ke_cmp_imm(WfEmit* e, uint8_t width, uint8_t reg, int32_t imm)
{
    WfOptPhysMop m = wf_ke_mop(WF_MOP2_CMP_RI, width, BUSTER_WF_EMIT_NONE, reg, BUSTER_WF_EMIT_NONE);
    m.flags = BUSTER_WF_PMOP_F_HAS_IMM;
    m.disp = imm;
    wf_ke_push(e, m);
}

static bool wf_ke_is_mask(uint8_t reg)
{
    return wf_b2_reg_rclass(reg) == WF_B2_RC_K;
}

static void wf_ke_move(WfEmit* e, uint8_t dst, uint8_t src, uint8_t width)
{
    if (dst != src && wf_ke_is_mask(dst))
    {
        wf_ke_vector(e, WF_VI_K_MOV, width, dst, src, BUSTER_WF_EMIT_NONE);
    }
    else if (dst != src && width > 16u)
    {
        wf_ke_vector(e, WF_VI_MOV_Q, width, dst, src, BUSTER_WF_EMIT_NONE);
    }
    else if (dst != src)
    {
        const bool xmm = dst >= BUSTER_WF_B2_XMM_BASE && src >= BUSTER_WF_B2_XMM_BASE;
        wf_ke_rr(e, WF_MOP2_MOV_RR, xmm ? 16u : width, dst, src, BUSTER_WF_EMIT_NONE);
    }
}

// SRC's low WIDTH bytes as 32 bits.
static void wf_ke_extend(WfEmit* e, uint8_t dst, uint8_t src, uint8_t width, bool is_signed)
{
    WfOptPhysMop m = wf_ke_mop(is_signed ? WF_MOP2_SEXT_RR : WF_MOP2_ZEXT_RR, 4u, dst, src, BUSTER_WF_EMIT_NONE);
    m.cc_scale = width;
    wf_ke_push(e, m);
}

// COUNT bytes, the first in VALUE's low byte.
static void wf_ke_raw(WfEmit* e, uint64_t value, uint8_t count)
{
    WfOptPhysMop m = wf_ke_mop(WF_MACH_RAW, count, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    m.disp = (int32_t)(uint32_t)value;
    m.imm32 = (int32_t)(uint32_t)(value >> 32);
    wf_ke_push(e, m);
}

// The vector instruction that loads WIDTH bytes into REG or, with STORES, stores them from there: for a mask, or for more than 16 bytes.
// WF_VI_NONE where a move that every function has does it.
static uint32_t wf_ke_mover(uint8_t reg, uint8_t width, bool stores)
{
    return wf_ke_is_mask(reg) ? (stores ? (uint32_t)WF_VI_K_STORE : (uint32_t)WF_VI_K_MOV)
           : width > 16u      ? (stores ? (uint32_t)WF_VI_STORE_Q : (uint32_t)WF_VI_LOAD_Q)
                              : (uint32_t)WF_VI_NONE;
}

// A register or memory at [BASE + DISP]; BASE rbp is the frame, whose displacements are final here.
static void wf_ke_load(WfEmit* e, uint8_t width, uint8_t dst, uint8_t base, int32_t disp)
{
    const uint32_t vi = wf_ke_mover(dst, width, false);
    WfOptPhysMop m = wf_ke_mop(vi != WF_VI_NONE ? wf_vi_op(vi) : WF_MOP2_LOAD, width, dst, base, BUSTER_WF_EMIT_NONE);
    m.cc_scale = vi != WF_VI_NONE ? wf_vi_cs(vi) : 0u;
    m.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | (base == BUSTER_WF_EMIT_RBP ? BUSTER_WF_PMOP_F_MEM_FRAME : 0u));
    m.src0_reg = base == BUSTER_WF_EMIT_RBP ? BUSTER_WF_EMIT_NONE : base;
    m.disp = disp;
    wf_ke_push(e, m);
}

static void wf_ke_store(WfEmit* e, uint8_t width, uint8_t src, uint8_t base, int32_t disp)
{
    const uint32_t vi = wf_ke_mover(src, width, true);
    WfOptPhysMop m = wf_ke_mop(vi != WF_VI_NONE ? wf_vi_op(vi) : WF_MOP2_STORE, width, BUSTER_WF_EMIT_NONE, base, BUSTER_WF_EMIT_NONE);
    m.cc_scale = vi != WF_VI_NONE ? wf_vi_cs(vi) : 0u;
    m.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | (base == BUSTER_WF_EMIT_RBP ? BUSTER_WF_PMOP_F_MEM_FRAME : 0u));
    m.src0_reg = base == BUSTER_WF_EMIT_RBP ? BUSTER_WF_EMIT_NONE : base;
    m.idx_reg = src;
    m.disp = disp;
    wf_ke_push(e, m);
}

// Where a spill slot is that B2 has at displacement DISP: a wide slot's is zero or more (WfOptB2FuncOut).
typedef struct WfEmitAt WfEmitAt;
struct WfEmitAt
{
    int32_t disp;
    uint8_t base;
};

static inline __attribute__((always_inline)) WfEmitAt wf_ke_slot(const WfEmit* e, int32_t disp)
{
    const bool wide = disp >= 0;
    return (WfEmitAt){ .disp = wide ? disp + e->slots_at : disp - e->bias, .base = wide ? e->slots_base : (uint8_t)BUSTER_WF_EMIT_RBP };
}

static void wf_ke_store_imm(WfEmit* e, uint8_t width, int32_t imm, uint8_t base, int32_t disp)
{
    WfOptPhysMop m = wf_ke_mop(WF_MOP2_STORE_MI, width, BUSTER_WF_EMIT_NONE, base, BUSTER_WF_EMIT_NONE);
    m.flags = (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_HAS_IMM |
                        (base == BUSTER_WF_EMIT_RBP ? BUSTER_WF_PMOP_F_MEM_FRAME : 0u));
    m.src0_reg = base == BUSTER_WF_EMIT_RBP ? BUSTER_WF_EMIT_NONE : base;
    m.disp = disp;
    m.imm32 = imm;
    wf_ke_push(e, m);
}

static void wf_ke_lea(WfEmit* e, uint8_t dst, uint8_t base, int32_t disp)
{
    const bool frame = base == BUSTER_WF_EMIT_RBP;
    WfOptPhysMop m = wf_ke_mop(frame ? WF_MOP2_LEA_FRAME : WF_MOP2_LEA_SIB, 8u, dst, frame ? BUSTER_WF_EMIT_NONE : base,
                                 BUSTER_WF_EMIT_NONE);
    m.flags = frame ? BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME : 0u;
    m.disp = disp;
    wf_ke_push(e, m);
}

static void wf_ke_lea_sym(WfEmit* e, uint8_t dst, uint32_t sym, int32_t disp)
{
    WfOptPhysMop m = wf_ke_mop(WF_MOP2_LEA_RIP, 8u, dst, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    m.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
    m.disp = disp;
    m.imm32 = (int32_t)sym;
    wf_ke_push(e, m);
}

// VALUE's low WIDTH bytes in REG, in the shortest move; no flag changes, since a comparison may stand before it.
static void wf_ke_const(WfEmit* e, uint8_t reg, uint64_t value, uint8_t width)
{
    const bool wide = width == 8u;
    WfOptPhysMop m = wf_ke_mop(WF_MOP2_MOV_RI32, 4u, reg, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    m.flags = BUSTER_WF_PMOP_F_HAS_IMM;
    m.disp = (int32_t)(uint32_t)value;
    if (wide && value > UINT32_MAX)
    {
        const bool fits = (int64_t)value >= INT32_MIN && (int64_t)value < 0;
        m.op = fits ? WF_MOP2_MOV_RI32 : WF_MOP2_MOV_RI64;
        m.width = 8u;
        m.imm32 = fits ? 0 : (int32_t)(uint32_t)(value >> 32);
    }
    wf_ke_push(e, m);
}

// A call of a library function, which takes and returns nothing of more than 16 bytes in a register.
static void wf_ke_call(WfEmit* e, uint32_t sym)
{
    wf_ke_clean_uppers(e, true);
    WfOptPhysMop m = wf_ke_mop(WF_MOP2_CALL_REL, 0u, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    m.imm32 = (int32_t)sym;
    wf_ke_push(e, m);
}

// A function constant's place, as a displacement from BUSTER_WF_EMIT_SYM_CONSTS.
static int32_t wf_ke_pool(WfEmit* e, uint64_t lo, uint64_t hi)
{
    WfOptEmitOut* const out = e->out;
    uint32_t k = 0u;
    while (k < out->const_count && (out->consts[k].lo != lo || out->consts[k].hi != hi))
    {
        k += 1u;
    }
    if (k == out->const_count)
    {
        if (k < e->const_cap)
        {
            out->consts[k] = (WfOptConst128){ .lo = lo, .hi = hi };
            out->const_count += 1u;
        }
        else
        {
            wf_ke_refuse(e, "the constant buffer is full");
            k = 0u;
        }
    }
    return (int32_t)(k * 16u);
}

// PREFIX, or none when that is 0, then 0F, MAP unless it is 0, OPCODE REG, RM and, when it isn't negative, IMM, an immediate
// byte. W is REX's.
static void wf_ke_sse_map(WfEmit* e, uint8_t prefix, uint8_t map, uint8_t opcode, uint8_t reg, uint8_t rm, bool w, int32_t imm)
{
    const uint32_t rex = 0x40u | (w ? 8u : 0u) | (((uint32_t)reg >> 1) & 4u) | (((uint32_t)rm >> 3) & 1u);
    const uint64_t modrm = 0xC0u | ((uint32_t)(reg & 7u) << 3) | (uint32_t)(rm & 7u);
    uint64_t bytes = opcode | (modrm << 8) | ((uint64_t)(imm & 0xFF) << 16);
    uint8_t n = imm >= 0 ? 3u : 2u;
    if (map != 0u)
    {
        bytes = map | (bytes << 8);
        n += 1u;
    }
    bytes = 0x0Fu | (bytes << 8);
    n += 1u;
    if (rex != 0x40u)
    {
        bytes = rex | (bytes << 8);
        n += 1u;
    }
    if (prefix != 0u)
    {
        bytes = prefix | (bytes << 8);
        n += 1u;
    }
    e->raw_regs |= (reg < BUSTER_WF_B2_XMM_BASE ? UINT32_C(1) << reg : 0u) | (rm < BUSTER_WF_B2_XMM_BASE ? UINT32_C(1) << rm : 0u);
    wf_ke_raw(e, bytes, n);
}

static void wf_ke_sse(WfEmit* e, uint8_t prefix, uint8_t opcode, uint8_t reg, uint8_t rm)
{
    wf_ke_sse_map(e, prefix, 0u, opcode, reg, rm, false, -1);
}

static void wf_ke_fconst(WfEmit* e, uint8_t reg, uint64_t lo, uint64_t hi, uint8_t width)
{
    if (lo == 0u && hi == 0u)
    {
        wf_ke_rr(e, WF_MACH_XORPS_ZERO, 16u, reg, reg, BUSTER_WF_EMIT_NONE);
    }
    else if (lo == UINT64_MAX && hi == UINT64_MAX)
    {
        wf_ke_sse(e, 0x66u, 0x76u, reg, reg); // pcmpeqd
    }
    else
    {
        WfOptPhysMop m = wf_ke_mop(WF_MOP2_LOAD, width, reg, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
        m.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
        m.disp = wf_ke_pool(e, lo, hi);
        m.imm32 = (int32_t)BUSTER_WF_EMIT_SYM_CONSTS;
        wf_ke_push(e, m);
    }
}

// The place of COUNT pieces of 16 bytes, repeated until there are WIDTH bytes, as a displacement from BUSTER_WF_EMIT_SYM_CONSTS.
static int32_t wf_ke_pool_whole(WfEmit* e, const WfOptConst128* pieces, uint32_t count, uint32_t width)
{
    WfOptEmitOut* const out = e->out;
    const uint32_t n = width / 16u;
    uint32_t at = 0u;
    uint32_t same = 0u;
    while (same < n && at + n <= out->const_count)
    {
        same = 0u;
        while (same < n && out->consts[at + same].lo == pieces[same % count].lo && out->consts[at + same].hi == pieces[same % count].hi)
        {
            same += 1u;
        }
        at += same < n ? 1u : 0u;
    }
    if (same < n && out->const_count + n > e->const_cap)
    {
        wf_ke_refuse(e, "the constant buffer is full");
        at = 0u;
    }
    else if (same < n)
    {
        at = out->const_count;
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            out->consts[at + k] = pieces[k % count];
        }
        out->const_count = at + n;
    }
    return (int32_t)(at * 16u);
}

// REG = a constant of WIDTH bytes, 32 or 64: COUNT pieces of 16, repeated until it is full. The zeros of a 16-byte instruction reach
// the register's end.
static BUSTER_B2_OUTLINE void wf_ke_wide_const(WfEmit* e, uint8_t reg, const WfOptConst128* pieces, uint32_t count, uint8_t width)
{
    const uint64_t word = pieces[0].lo;
    bool same = true;
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        same = same && pieces[k].lo == word && pieces[k].hi == word;
    }
    if (same && word == 0u)
    {
        wf_ke_vector(e, WF_VI_XOR_D, 16u, reg, reg, reg);
    }
    else if (same && word == UINT64_MAX && wf_vi_has(WF_VI_TERN_D, width, e->fn->isa))
    {
        WfOptPhysMop m = wf_ke_mop(wf_vi_op(WF_VI_TERN_D), width, reg, reg, reg);
        m.cc_scale = wf_vi_cs(WF_VI_TERN_D);
        m.idx_reg = reg;
        m.disp = 0xFF;
        wf_ke_push(e, m);
    }
    else
    {
        const uint32_t vi = same ? WF_VI_REPEAT_Q : WF_VI_LOAD_Q;
        WfOptPhysMop m = wf_ke_mop(wf_vi_op(vi), width, reg, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
        m.cc_scale = wf_vi_cs(vi);
        m.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
        m.disp = same ? wf_ke_pool(e, word, word) : wf_ke_pool_whole(e, pieces, count, width);
        m.imm32 = (int32_t)BUSTER_WF_EMIT_SYM_CONSTS;
        wf_ke_push(e, m);
    }
}

// ---------------------------------------------------------------------------
// Labels, branches and edges
// ---------------------------------------------------------------------------

static uint32_t wf_ke_new_label(WfEmit* e)
{
    uint32_t label = 0u;
    if (e->label_count < e->label_cap)
    {
        label = e->label_count;
        e->out->label_op[label] = 0u;
        e->label_count += 1u;
    }
    else
    {
        wf_ke_refuse(e, "the label buffer is full");
    }
    return label;
}

static void wf_ke_place(WfEmit* e, uint32_t label)
{
    e->out->label_op[label] = e->op_count;
    e->placed_at = e->op_count;
}

__attribute__((noinline, cold))
static void wf_ke_grow_eh_cold(WfEmit* e)
{
    const uint32_t next_cap = e->eh_cap * 2u;
    WfOptEmitEh* const grown = (WfOptEmitEh*)wf_opt_ir_arena_alloc(e->arena, (size_t)next_cap * sizeof(WfOptEmitEh), 64u);
    if (grown == NULL)
    {
        wf_ke_refuse(e, "no memory to emit it");
    }
    else
    {
        memcpy(grown, e->out->eh_events, (size_t)e->out->eh_event_count * sizeof(WfOptEmitEh));
        e->out->eh_events = grown;
        e->eh_cap = next_cap;
    }
}

__attribute__((noinline))
static void wf_ke_note_eh(WfEmit* e, uint8_t kind, uint8_t reg, uint8_t src_reg)
{
    if (BUSTER_UNLIKELY(e->out->eh_event_count >= e->eh_cap))
    {
        wf_ke_grow_eh_cold(e);
    }
    if (BUSTER_LIKELY(e->out->eh_event_count < e->eh_cap))
    {
        e->out->eh_events[e->out->eh_event_count] = (WfOptEmitEh){
            .op_idx = e->op_count,
            .kind = kind,
            .reg = reg,
            .src_reg = src_reg,
            .pad = 0u,
        };
        e->out->eh_event_count += 1u;
    }
}

__attribute__((noinline, cold))
static void wf_ke_note_eh_borrow_cold(WfEmit* e, uint8_t kind, uint8_t reg)
{
    bool unsaved = reg < 16u && (((uint32_t)BUSTER_WF_B2_GPR_CALLEE_MASK >> reg) & 1u) != 0u;
    for (uint32_t k = 0u; k < e->pushes; k += 1u)
    {
        unsaved = unsaved && wf_b2_saved_gprs[k] != reg;
    }
    if (unsaved)
    {
        wf_ke_note_eh(e, kind, reg, 0u);
    }
}

static BUSTER_WF_COLD void wf_ke_record_branch_cold(WfEmit* e, uint32_t op_idx)
{
    if (e->arena == NULL || e->br_overflow)
    {
        e->br_overflow = true;
    }
    else
    {
        const uint32_t next_cap = e->br_cap < 256 ? 256 : e->br_cap * 2;
        uint32_t* const grown = (uint32_t*)wf_opt_ir_arena_alloc(e->arena, (size_t)next_cap * sizeof(uint32_t), 64);
        if (grown != NULL)
        {
            if (e->br_count != 0)
            {
                memcpy(grown, e->br_ops, (size_t)e->br_count * sizeof(uint32_t));
            }
            e->br_ops = grown;
            e->br_cap = next_cap;
            e->br_ops[e->br_count] = op_idx;
            e->br_count += 1;
        }
        else
        {
            e->br_overflow = true;
        }
    }
}

static inline void wf_ke_record_branch(WfEmit* e, uint32_t op_idx)
{
    if (BUSTER_LIKELY(e->br_count < e->br_cap))
    {
        e->br_ops[e->br_count] = op_idx;
        e->br_count += 1;
    }
    else
    {
        wf_ke_record_branch_cold(e, op_idx);
    }
}

static void wf_ke_jcc(WfEmit* e, uint8_t cc, uint32_t label)
{
    WfOptPhysMop m = wf_ke_mop(WF_MOP2_JCC, 0u, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    m.cc_scale = cc;
    m.disp = (int32_t)label;
    wf_ke_record_branch(e, e->op_count);
    wf_ke_push(e, m);
}

static void wf_ke_jmp(WfEmit* e, uint32_t label)
{
    WfOptPhysMop m = wf_ke_mop(WF_MOP2_JMP, 0u, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    m.disp = (int32_t)label;
    e->jmp_count += 1;
    wf_ke_record_branch(e, e->op_count);
    wf_ke_push(e, m);
}

#define BUSTER_WF_EMIT_CC_AE 3u
#define BUSTER_WF_EMIT_CC_E 4u
#define BUSTER_WF_EMIT_CC_NE 5u
#define BUSTER_WF_EMIT_CC_A 7u
#define BUSTER_WF_EMIT_CC_P 10u
#define BUSTER_WF_EMIT_CC_NP 11u
#define BUSTER_WF_EMIT_CC_L 12u
#define BUSTER_WF_EMIT_CC_G 15u

// Goes to LABEL when CC holds, one of B2's two float conditions included; else on.
static void wf_ke_branch(WfEmit* e, uint8_t cc, uint32_t label)
{
    if (cc == BUSTER_WF_B2_CC_UNE)
    {
        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_NE, label);
        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_P, label);
    }
    else if (cc == BUSTER_WF_B2_CC_OEQ)
    {
        const uint32_t past = wf_ke_new_label(e);
        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_NE, past);
        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_NP, label);
        wf_ke_place(e, past);
    }
    else
    {
        wf_ke_jcc(e, cc, label);
    }
}

static void wf_ke_ops(WfEmit* e, const WfOptPhysMop* m, uint32_t count);

static uint32_t wf_ke_edge_count(const WfEmit* e, uint32_t edge)
{
    return e->b2->edge_mop_count != 0u ? e->b2->edge_mop_cnt[edge] : 0u;
}

// The moves of EDGE, plain operations that never branch.
static void wf_ke_edge_moves(WfEmit* e, uint32_t edge)
{
    const uint32_t count = wf_ke_edge_count(e, edge);
    if (count != 0u)
    {
        wf_ke_ops(e, e->b2->edge_mops + e->b2->edge_mop_off[edge], count);
    }
}

// Whether EDGE's moves need a place of their own: its source has other successors and its target other predecessors.
static bool wf_ke_edge_critical(const WfEmit* e, uint32_t edge)
{
    return wf_ke_edge_count(e, edge) != 0u && e->fn->blocks[e->fn->succs[edge]].pred_count > 1u;
}

static uint32_t wf_ke_stub(WfEmit* e, uint32_t edge)
{
    const uint32_t label = wf_ke_new_label(e);
    e->stubs[e->stub_count] = (WfEmitStub){ .label = label, .edge = edge };
    e->stub_count += 1u;
    return label;
}

// The label of the way along EDGE from a branch: the target, or a stub that makes the edge's moves first.
static uint32_t wf_ke_edge_label(WfEmit* e, uint32_t edge)
{
    return wf_ke_edge_critical(e, edge) ? wf_ke_stub(e, edge) : e->fn->succs[edge];
}

static void wf_ke_way_on(WfEmit* e, uint32_t target)
{
    if (target != e->next_label)
    {
        wf_ke_jmp(e, target);
    }
}

// A two-way branch. The side that needs moves, or the block laid out next, is the one that follows the branch.
static void wf_ke_cond(WfEmit* e, uint8_t cc)
{
    const uint32_t yes = e->fn->blocks[e->cur_bb].succ_off;
    const uint32_t no = yes + 1u;
    const bool yes_moves = wf_ke_edge_critical(e, yes);
    const bool no_moves = wf_ke_edge_critical(e, no);
    // If neither block is next, the branch goes to the one in the deeper loop, and a jump behind it to the other.
    const bool yes_rare = e->fn->succs[no] != e->next_label && e->b2->loop_depth[e->fn->succs[yes]] < e->b2->loop_depth[e->fn->succs[no]];
    const bool yes_follows = yes_moves != no_moves ? yes_moves : e->fn->succs[yes] == e->next_label || yes_rare;
    // A lone critical edge always follows. Only two critical edges need a stub.
    const uint32_t taken = yes_follows ? no : yes;
    wf_ke_branch(e, yes_follows ? cc ^ 1u : cc, yes_moves && no_moves ? wf_ke_stub(e, taken) : e->fn->succs[taken]);
    const uint32_t follows = yes_follows ? yes : no;
    if (yes_moves || no_moves)
    {
        wf_ke_edge_moves(e, follows);
    }
    wf_ke_way_on(e, e->fn->succs[follows]);
}

// ---------------------------------------------------------------------------
// Parallel copies between registers
// ---------------------------------------------------------------------------

// Copy r: register r takes from[r]'s value, or, as kind[r] says, something read through it. REG_NONE: none.
enum WfEmitCopyKind
{
    WF_KE_COPY_MOVE,
    WF_KE_COPY_LOAD, // width[r] bytes at [from[r] + at[r]]
    WF_KE_COPY_LOW,  // the low half of a vector register, to a general one
    WF_KE_COPY_HIGH,
    WF_KE_COPY_WIDE, // width[r] bytes, 32 or 64, of a vector register
};

typedef struct WfEmitCopies WfEmitCopies;
struct WfEmitCopies
{
    uint8_t from[BUSTER_WF_B2_PHYS_REG_COUNT];
    uint8_t kind[BUSTER_WF_B2_PHYS_REG_COUNT];
    uint8_t width[BUSTER_WF_B2_PHYS_REG_COUNT]; // these two only where the kind says so
    int32_t at[BUSTER_WF_B2_PHYS_REG_COUNT];
};

static void wf_ke_copies_init(WfEmitCopies* c)
{
    memset(c->from, (int)BUSTER_WF_EMIT_NONE, sizeof(c->from));
    memset(c->kind, WF_KE_COPY_MOVE, sizeof(c->kind));
}

// Exchanges two registers, vector ones up to byte WIDTH or 16.
static void wf_ke_swap(WfEmit* e, uint8_t a, uint8_t b, uint8_t width)
{
    if ((a < BUSTER_WF_B2_XMM_BASE) != (b < BUSTER_WF_B2_XMM_BASE))
    {
        wf_ke_refuse(e, "arguments that trade general and vector registers");
    }
    else if (a < BUSTER_WF_B2_XMM_BASE)
    {
        wf_ke_rr(e, WF_MOP2_XCHG_RR, 8u, a, b, BUSTER_WF_EMIT_NONE);
    }
    else if (width > 16u)
    {
        wf_ke_vector(e, WF_VI_XOR_Q, width, a, a, b);
        wf_ke_vector(e, WF_VI_XOR_Q, width, b, b, a);
        wf_ke_vector(e, WF_VI_XOR_Q, width, a, a, b);
    }
    else
    {
        wf_ke_rr(e, WF_MACH_XORPS, 16u, a, a, b);
        wf_ke_rr(e, WF_MACH_XORPS, 16u, b, b, a);
        wf_ke_rr(e, WF_MACH_XORPS, 16u, a, a, b);
    }
}

// A vector register's high half, through the frame: baseline x86-64 has no move for it that spares every other register.
static void wf_ke_high_half(WfEmit* e, uint8_t dst, uint8_t src)
{
    const int32_t at = -(int32_t)e->scratch;
    wf_ke_store(e, 16u, src, BUSTER_WF_EMIT_RBP, at);
    wf_ke_load(e, 8u, dst, BUSTER_WF_EMIT_RBP, at + 8);
}

static void wf_ke_copy_one(WfEmit* e, const WfEmitCopies* c, uint8_t dst)
{
    const uint8_t src = c->from[dst];
    switch (c->kind[dst])
    {
        case WF_KE_COPY_LOAD:
            wf_ke_load(e, c->width[dst], dst, src, c->at[dst]);
            break;
        case WF_KE_COPY_HIGH:
            wf_ke_high_half(e, dst, src);
            break;
        case WF_KE_COPY_WIDE:
            wf_ke_move(e, dst, src, c->width[dst]);
            break;
        default:
            wf_ke_move(e, dst, src, 8u);
            break;
    }
}

// Every copy whose target no other pending copy still reads, until only cycles are left; an exchange then finishes a move
// of a cycle, or leaves a load reading its own target, and the rest of the cycle a register shorter.
static void wf_ke_copies(WfEmit* e, WfEmitCopies* c)
{
    static const uint8_t numbers[BUSTER_WF_B2_PHYS_REG_COUNT] __attribute__((aligned(64))) = {
        0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
        32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
    };
    const __m512i v_from = _mm512_loadu_si512((const void*)c->from);
    const __m512i v_kind = _mm512_loadu_si512((const void*)c->kind);
    const uint64_t copied = _mm512_cmpneq_epi8_mask(v_from, _mm512_set1_epi8((char)BUSTER_WF_EMIT_NONE));
    const uint64_t wide = _mm512_mask_cmpeq_epi8_mask(copied, v_kind, _mm512_set1_epi8(WF_KE_COPY_WIDE));
    const uint64_t moved = wide | _mm512_cmpeq_epi8_mask(v_kind, _mm512_set1_epi8(WF_KE_COPY_MOVE));
    // A move of a register to itself is none.
    uint64_t pending = copied & ~(moved & _mm512_cmpeq_epi8_mask(v_from, _mm512_load_si512((const void*)numbers)));
    uint8_t widest = 16u;
    for (uint64_t todo = wide; todo != 0u; todo &= todo - 1u)
    {
        const uint32_t r = (uint32_t)__builtin_ctzll(todo);
        widest = c->width[r] > widest ? c->width[r] : widest;
    }
    while (pending != 0u)
    {
        uint64_t read = 0u; // by a copy to another register
        for (uint64_t todo = pending; todo != 0u; todo &= todo - 1u)
        {
            const uint32_t r = (uint32_t)__builtin_ctzll(todo);
            read |= c->from[r] != r ? UINT64_C(1) << c->from[r] : 0u;
        }
        const uint64_t ready = pending & ~read;
        if (ready != 0u)
        {
            const uint8_t dst = (uint8_t)__builtin_ctzll(ready);
            wf_ke_copy_one(e, c, dst);
            pending &= ~(UINT64_C(1) << dst);
        }
        else
        {
            // Every pending target is read by another copy, so there is one that doesn't read itself.
            uint8_t dst = 0u;
            for (uint64_t todo = pending; todo != 0u; todo &= todo - 1u)
            {
                const uint8_t r = (uint8_t)__builtin_ctzll(todo);
                dst = c->from[r] != r ? r : dst;
            }
            const uint8_t src = c->from[dst];
            wf_ke_swap(e, dst, src, widest);
            for (uint64_t todo = pending; todo != 0u; todo &= todo - 1u)
            {
                const uint32_t r = (uint32_t)__builtin_ctzll(todo);
                c->from[r] = c->from[r] == dst ? src : c->from[r] == src ? dst : c->from[r];
                const bool stays = c->from[r] == r && (c->kind[r] == WF_KE_COPY_MOVE || c->kind[r] == WF_KE_COPY_WIDE);
                pending &= stays ? ~(UINT64_C(1) << r) : UINT64_MAX;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// The calling convention
// ---------------------------------------------------------------------------

// Of the COUNT arguments at M, in a function that writes to an upper half: a value of more than 16 bytes in a register moves whole, and
// the call that gets one must not have a vzeroupper before it.
static BUSTER_B2_OUTLINE void wf_ke_wide_args(WfEmit* e, WfEmitCopies* c, const WfOptPhysMop* m, uint32_t count)
{
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        const uint8_t reg = m[k].cc_scale & 31u;
        const bool wide = m[k].width > 16u;
        e->passes_wide = e->passes_wide || wide;
        c->kind[reg] = wide && c->kind[reg] == WF_KE_COPY_MOVE ? WF_KE_COPY_WIDE : c->kind[reg];
    }
}

// The register arguments from op I on, and what follows them. Returns the op after them.
static uint32_t wf_ke_args(WfEmit* e, const WfOptPhysMop* m, uint32_t i, uint32_t count)
{
    WfEmitCopies c;
    wf_ke_copies_init(&c);
    uint32_t taken = 0u;
    uint32_t end = i;
    for (; end < count && m[end].op == WF_MOP2_ARG_MOV; end += 1u)
    {
        const WfOptPhysMop a = m[end];
        const uint8_t reg = a.cc_scale & 31u;
        const bool through = a.imm32 == BUSTER_WF_B2_ARG_AT && (a.flags & BUSTER_WF_PMOP_F_HAS_IMM) == 0u;
        const bool half = a.imm32 == BUSTER_WF_B2_ARG_HALF && (a.flags & BUSTER_WF_PMOP_F_HAS_IMM) == 0u;
        taken |= UINT32_C(1) << reg;
        c.from[reg] = a.src0_reg;
        c.kind[reg] = through ? WF_KE_COPY_LOAD : half && a.disp != 0 ? WF_KE_COPY_HIGH : half ? WF_KE_COPY_LOW : WF_KE_COPY_MOVE;
        c.width[reg] = a.width;
        c.at[reg] = a.disp;
    }
    if (BUSTER_UNLIKELY(e->dirty))
    {
        wf_ke_wide_args(e, &c, m + i, end - i);
    }
    // A callee in a register that an argument takes, or that the count of vector registers takes, moves with them.
    if (end < count && m[end].op == WF_MOP2_CALL_IND && m[end].src0_reg < 16u)
    {
        const uint8_t callee = m[end].src0_reg;
        const bool counted = (m[end].cc_scale & 15u) != 0u && callee == BUSTER_WF_EMIT_RAX;
        if (counted || ((taken >> callee) & 1u) != 0u)
        {
            c.from[BUSTER_WF_B2_GPR_R11] = callee;
            e->callee = BUSTER_WF_B2_GPR_R11;
        }
    }
    wf_ke_copies(e, &c);
    // Nothing left to read is in a register now.
    for (uint32_t k = i; k < end; k += 1u)
    {
        const WfOptPhysMop a = m[k];
        const uint8_t reg = a.cc_scale & 31u;
        const bool xmm = reg >= BUSTER_WF_B2_XMM_BASE;
        const bool mem = (a.flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
        const bool is_signed = (a.cc_scale & BUSTER_WF_B2_ARG_SIGNED) != 0u;
        const bool narrow = !xmm && a.width < 4u;
        const bool through = (a.imm32 & 0xFF) == BUSTER_WF_B2_ARG_AT && (a.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && mem;
        if (through)
        {
            // An aggregate's address is in the slot. rax passes nothing, and its count comes after this.
            wf_ke_load(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, a.disp - e->bias);
            wf_ke_load(e, a.width, reg, BUSTER_WF_EMIT_RAX, a.imm32 >> 8);
        }
        else if ((a.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && mem && !(narrow && is_signed))
        {
            // A narrow load clears the bits above.
            const WfEmitAt slot = wf_ke_slot(e, a.disp);
            wf_ke_load(e, a.width, reg, slot.base, slot.disp);
        }
        else if ((a.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && mem)
        {
            wf_ke_load(e, a.width, reg, BUSTER_WF_EMIT_RBP, a.disp - e->bias);
            wf_ke_extend(e, reg, reg, a.width, true);
        }
        else if ((a.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
        {
            const int32_t align = a.imm32 > 16 ? a.imm32 : 0;
            wf_ke_lea(e, reg, BUSTER_WF_EMIT_RBP, a.disp - e->bias + (align != 0 ? align - 16 : 0));
            if (align != 0)
            {
                wf_ke_ri(e, WF_MOP2_AND_RI, 8, reg, -align);
            }
        }
        else if ((a.flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u && mem)
        {
            wf_ke_lea_sym(e, reg, (uint32_t)a.imm32, 0);
        }
        else if ((a.flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
        {
            WfOptPhysMop at = wf_ke_mop(WF_MACH_LEA_LABEL, 8u, reg, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
            at.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
            at.disp = (int32_t)e->block_label[(uint32_t)a.imm32];
            e->has_lea_label = true;
            wf_ke_push(e, at);
        }
        else if ((a.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
        {
            const uint64_t value = wf_ir_aux_pack((uint32_t)a.disp, (uint32_t)a.imm32);
            if (xmm && a.width > 16u)
            {
                wf_ke_wide_const(e, reg, &e->fn->const_pool[(uint32_t)a.disp], (uint32_t)a.imm32, a.width);
            }
            else if (xmm && a.width == 16u)
            {
                const WfOptConst128 v = e->fn->const_pool[(uint32_t)a.disp];
                wf_ke_fconst(e, reg, v.lo, v.hi, 16u);
            }
            else if (xmm)
            {
                wf_ke_fconst(e, reg, value, 0u, a.width);
            }
            else if (narrow)
            {
                const uint32_t bits = 32u - 8u * a.width;
                const uint32_t up = (uint32_t)value << bits;
                wf_ke_const(e, reg, is_signed ? (uint32_t)((int32_t)up >> bits) : up >> bits, 4u);
            }
            else
            {
                wf_ke_const(e, reg, value, a.width);
            }
        }
        else if (narrow && a.src0_reg != BUSTER_WF_EMIT_NONE)
        {
            wf_ke_extend(e, reg, reg, a.width, is_signed);
        }
    }
    return end;
}

static void wf_ke_x87(WfEmit* e, uint32_t opcode, uint32_t extension, int32_t disp);

#define BUSTER_WF_EMIT_FLD_M80 0xDBu, 5u
#define BUSTER_WF_EMIT_FSTP_M80 0xDBu, 7u

static void wf_ke_call_op(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t al = m.cc_scale & 15u;
    const uint8_t how = m.cc_scale & (BUSTER_WF_B2_RESULT_X87 | BUSTER_WF_B2_RESULT_PAIR);
    const uint8_t result = m.dst_reg;
    if (al != 0u)
    {
        wf_ke_const(e, BUSTER_WF_EMIT_RAX, al - 1u, 4u);
    }
    if (m.op == WF_MOP2_CALL_IND && e->callee != BUSTER_WF_EMIT_NONE)
    {
        m.src0_reg = e->callee;
    }
    m.disp = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u ? m.disp - e->bias : 0;
    m.cc_scale = 0u;
    m.width = 0u; // the result's, which the instruction doesn't have
    m.dst_reg = BUSTER_WF_EMIT_NONE;
    m.imm32 = m.op == WF_MOP2_CALL_REL ? m.imm32 : 0;
    e->callee = BUSTER_WF_EMIT_NONE;
    if (BUSTER_UNLIKELY(e->dirty))
    {
        wf_ke_clean_uppers(e, !e->passes_wide);
        e->passes_wide = false;
    }
    wf_ke_push(e, m);
    // long double and __int128 results move to the vector register that holds them everywhere else.
    const int32_t at = -(int32_t)e->scratch;
    if (how == BUSTER_WF_B2_RESULT_X87)
    {
        wf_ke_x87(e, BUSTER_WF_EMIT_FSTP_M80, at);
    }
    else if (how == BUSTER_WF_B2_RESULT_PAIR)
    {
        wf_ke_store(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, at);
        wf_ke_store(e, 8u, BUSTER_WF_B2_GPR_RDX, BUSTER_WF_EMIT_RBP, at + 8);
    }
    if (how != 0u && result != BUSTER_WF_EMIT_NONE)
    {
        wf_ke_load(e, 16u, result, BUSTER_WF_EMIT_RBP, at);
    }
}

// The registers that System V returns an aggregate of class CLS in: rax, rdx and xmm0, xmm1, in order for its parts.
static uint8_t wf_ke_result_reg(uint8_t cls, uint32_t part)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    const uint8_t first = wf_ir_abi_part(cls, 0u);
    const bool second = part != 0u && (first == kind || (first > 1u && kind > 1u));
    return kind == 0u   ? BUSTER_WF_EMIT_NONE
           : kind == 1u ? (uint8_t)(second ? BUSTER_WF_B2_GPR_RDX : BUSTER_WF_EMIT_RAX)
                        : (uint8_t)(BUSTER_WF_B2_XMM_BASE + (second ? 1u : 0u));
}

static void wf_ke_result(WfEmit* e, WfOptPhysMop m)
{
    const int32_t at = m.disp - e->bias;
    if (m.cc_scale == WF_IR_ABI_X87)
    {
        wf_ke_x87(e, BUSTER_WF_EMIT_FSTP_M80, at);
    }
    for (uint32_t part = 0u; part < 2u; part += 1u)
    {
        const uint8_t reg = wf_ke_result_reg(m.cc_scale, part);
        if (reg != BUSTER_WF_EMIT_NONE)
        {
            wf_ke_store(e, wf_ir_abi_part_bytes(m.cc_scale), reg, BUSTER_WF_EMIT_RBP, at + 8 * (int32_t)part);
        }
    }
}

// A run of 1-2 register-mode RESULTs after a call or divide. Spill stores first, then parallel register copies.
static BUSTER_WF_EMIT_PROMO_COLD uint32_t wf_ke_results(WfEmit* e, const WfOptPhysMop* m, uint32_t i, uint32_t count)
{
    WfEmitCopies c;
    wf_ke_copies_init(&c);
    uint32_t end = i;
    while (end < count && m[end].op == WF_MOP2_RESULT &&
           ((m[end].flags & BUSTER_WF_PMOP_F_MEM_FRAME) == 0u || (m[end].flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u))
    {
        const WfOptPhysMop r = m[end];
        if (r.dst_reg == BUSTER_WF_EMIT_NONE)
        {
            const WfEmitAt to = wf_ke_slot(e, r.disp);
            wf_ke_store(e, r.width, r.cc_scale, to.base, to.disp);
        }
        else
        {
            const uint8_t dst = r.dst_reg & (BUSTER_WF_B2_PHYS_REG_COUNT - 1u);
            c.from[dst] = r.cc_scale;
            if (BUSTER_UNLIKELY(r.width > 16u))
            {
                c.kind[dst] = WF_KE_COPY_WIDE;
                c.width[dst] = r.width;
            }
        }
        end += 1u;
    }
    wf_ke_copies(e, &c);
    return end;
}

static void wf_ke_places(WfEmit* e)
{
    const WfOptFunc* const fn = e->fn;
    WfEmitPlaces* const p = &e->places;
    p->end = 16;
    p->gprs = e->hidden ? 1u : 0u;
    // PARAM rows are the first of the entry block, one for each parameter.
    for (uint32_t k = 0u; k < fn->param_count; k += 1u)
    {
        const uint8_t ty = e->mod->param_tys[fn->param_off + k];
        const WfOptInst* const row = &fn->insts[fn->blocks[0].inst_off + k];
        const WfOptInstAux* const aux = &fn->aux[fn->blocks[0].inst_off + k];
        const bool agg = ty == WF_IR_TY_AGG;
        const uint8_t cls = agg && row->op == WF_IR_OP_PARAM ? (uint8_t)(aux->meta >> BUSTER_WF_IR_ABI_SHIFT)
                            : ty == WF_IR_TY_I128            ? (uint8_t)WF_IR_ABI_INT_INT
                            : ty == WF_IR_TY_F80             ? (uint8_t)WF_IR_ABI_X87
                            : ty == WF_IR_TY_V128            ? (uint8_t)WF_IR_ABI_VEC16
                            : ty == WF_IR_TY_V256            ? (uint8_t)WF_IR_ABI_VEC32
                            : ty == WF_IR_TY_V512            ? (uint8_t)WF_IR_ABI_VEC64
                            : wf_b2_type_rclass(ty) == WF_B2_RC_XMM ? (uint8_t)WF_IR_ABI_SSE
                                                                    : (uint8_t)WF_IR_ABI_INT;
        const uint32_t size = agg ? wf_ir_aux_hi(aux->imm_u64) : wf_b2_type_width(ty);
        const uint32_t g0 = p->gprs;
        const uint32_t x0 = p->xmms;
        p->cls[k] = cls;
        p->reg[k][0] = BUSTER_WF_EMIT_NONE;
        p->reg[k][1] = BUSTER_WF_EMIT_NONE;
        if (cls != WF_IR_ABI_EMPTY && wf_ir_abi_takes_regs(cls, &p->gprs, &p->xmms))
        {
            uint32_t g = g0;
            uint32_t x = x0;
            p->wide = p->wide || wf_ir_abi_part_bytes(cls) > 16u;
            for (uint32_t part = 0u; part < 2u; part += 1u)
            {
                const uint8_t kind = wf_ir_abi_part(cls, part);
                p->reg[k][part] = kind == 1u  ? wf_b2_sysv_gpr_args[g < 6u ? g : 5u]
                                  : kind > 1u ? (uint8_t)(BUSTER_WF_B2_XMM_BASE + x)
                                              : BUSTER_WF_EMIT_NONE;
                g += kind == 1u ? 1u : 0u;
                x += kind > 1u ? 1u : 0u;
            }
        }
        else if (cls != WF_IR_ABI_EMPTY)
        {
            // The arguments start 16 bytes above rbp, and that is what has their largest alignment.
            const int32_t align = ty == WF_IR_TY_I128 ? 16 : (int32_t)wf_ir_abi_align(cls);
            p->end = ((p->end - 16 + align - 1) & -align) + 16;
            p->stack[k] = p->end;
            p->end += (int32_t)((size + 7u) & ~7u);
        }
    }
}

// Where parameter K is, an aggregate that didn't come in registers, from rbp. An empty one came nowhere and has nothing to read, but
// its address may still be asked for.
static int32_t wf_ke_param_at(const WfEmit* e, const WfEmitPlaces* p, uint32_t k)
{
    return p->cls[k] == WF_IR_ABI_EMPTY ? -(int32_t)e->scratch : p->stack[k];
}

// Cold entry-block parameter emission when one or more aggregate parameters are unpacked directly from registers/stack parts.
static BUSTER_WF_EMIT_PROMO_COLD void wf_ke_params_parts_cold(WfEmit* e, const WfOptPhysMop* m, uint32_t count,
                                                              const WfEmitPlaces* p)
{
    WfEmitCopies c;
    wf_ke_copies_init(&c);
    for (uint32_t i = 0u; i < count && e->refused == NULL; i += 1u)
    {
        const uint32_t k = (uint32_t)m[i].imm32;
        const int32_t slot = m[i].disp - e->bias;
        const bool part_mode = m[i].cc_scale != 0u;
        const uint32_t part = part_mode ? (uint32_t)(m[i].cc_scale - 1u) : 0u;
        const bool in_reg = k < BUSTER_WF_IR_MAX_ARGS && (p->reg[k][0] != BUSTER_WF_EMIT_NONE || p->reg[k][1] != BUSTER_WF_EMIT_NONE);
        if (m[i].op == WF_MOP2_LEA_FRAME && i + 1u < count && m[i + 1u].op == WF_MOP2_SPILL_STORE)
        {
            wf_ke_lea(e, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, slot);
            wf_ke_store(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, m[i + 1u].disp - e->bias);
        }
        else if (m[i].op != WF_MOP2_PARAM_IN)
        {
            // An address that stays in a register: below.
        }
        else if (k >= e->fn->param_count || k >= BUSTER_WF_IR_MAX_ARGS || part >= 2u)
        {
            wf_ke_refuse(e, "a parameter has no type");
        }
        else if (!part_mode && m[i].width == 16u && in_reg && p->cls[k] == WF_IR_ABI_INT_INT)
        {
            const bool to_reg = m[i].dst_reg != BUSTER_WF_EMIT_NONE;
            const int32_t at = to_reg ? -(int32_t)(e->pairs - 16u * k) : slot;
            wf_ke_store(e, 8u, p->reg[k][0], BUSTER_WF_EMIT_RBP, at);
            wf_ke_store(e, 8u, p->reg[k][1], BUSTER_WF_EMIT_RBP, at + 8);
        }
        else if (m[i].dst_reg != BUSTER_WF_EMIT_NONE)
        {
            const uint8_t dst = m[i].dst_reg & (BUSTER_WF_B2_PHYS_REG_COUNT - 1u);
            c.from[dst] = in_reg ? p->reg[k][part] : BUSTER_WF_EMIT_NONE;
            if (BUSTER_UNLIKELY(m[i].width > 16u))
            {
                c.kind[dst] = WF_KE_COPY_WIDE;
                c.width[dst] = m[i].width;
            }
        }
        else if (in_reg && part_mode)
        {
            const WfEmitAt to = wf_ke_slot(e, m[i].disp);
            wf_ke_store(e, m[i].width, p->reg[k][part], to.base, to.disp);
        }
        else if (in_reg)
        {
            const bool agg = (m[i].flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u;
            for (uint32_t pt = 0u; pt < 2u; pt += 1u)
            {
                if (p->reg[k][pt] != BUSTER_WF_EMIT_NONE)
                {
                    const uint8_t width = agg ? wf_ir_abi_part_bytes(p->cls[k]) : m[i].width;
                    const WfEmitAt to = wf_ke_slot(e, m[i].disp);
                    wf_ke_store(e, width, p->reg[k][pt], to.base, to.disp + 8 * (int32_t)pt);
                }
            }
        }
        else if (!part_mode && (m[i].flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u && e->mod->param_tys[e->fn->param_off + k] == WF_IR_TY_AGG)
        {
            wf_ke_lea(e, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, wf_ke_param_at(e, p, k));
            wf_ke_store(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, slot);
        }
        else if (p->cls[k] != WF_IR_ABI_EMPTY)
        {
            const bool agg = !part_mode && (m[i].flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u;
            if (m[i].width > 16u)
            {
                const WfEmitAt to = wf_ke_slot(e, m[i].disp);
                wf_ke_load(e, m[i].width, e->free_vector, BUSTER_WF_EMIT_RBP, p->stack[k] + 8 * (int32_t)part);
                wf_ke_store(e, m[i].width, e->free_vector, to.base, to.disp);
                continue;
            }
            const uint32_t words = agg ? wf_ir_abi_copy_bytes(p->cls[k]) / 8u : m[i].width == 16u ? 2u : 1u;
            const uint32_t size = agg ? wf_ir_aux_hi(e->fn->aux[e->fn->blocks[0].inst_off + k].imm_u64) : 8u * words;
            const int32_t base_off = p->stack[k] + 8 * (int32_t)part;
            for (uint32_t w = 0u; w < words && 8u * w < size; w += 1u)
            {
                wf_ke_load(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, base_off + 8 * (int32_t)w);
                wf_ke_store(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, slot + 8 * (int32_t)w);
            }
        }
    }
    wf_ke_copies(e, &c);
    for (uint32_t i = 0u; i < count && e->refused == NULL; i += 1u)
    {
        const uint32_t k = (uint32_t)m[i].imm32;
        const uint8_t dst = m[i].dst_reg;
        const bool part_mode = m[i].cc_scale != 0u;
        const uint32_t part = part_mode ? (uint32_t)(m[i].cc_scale - 1u) : 0u;
        if (m[i].op == WF_MOP2_LEA_FRAME && !(i + 1u < count && m[i + 1u].op == WF_MOP2_SPILL_STORE))
        {
            wf_ke_lea(e, dst, BUSTER_WF_EMIT_RBP, m[i].disp - e->bias);
        }
        else if (m[i].op != WF_MOP2_PARAM_IN)
        {
            // It went to its slot above.
        }
        else if (dst != BUSTER_WF_EMIT_NONE && p->reg[k][0] == BUSTER_WF_EMIT_NONE && p->reg[k][1] == BUSTER_WF_EMIT_NONE)
        {
            const bool agg = e->mod->param_tys[e->fn->param_off + k] == WF_IR_TY_AGG;
            if (agg && !part_mode)
            {
                wf_ke_lea(e, dst, BUSTER_WF_EMIT_RBP, wf_ke_param_at(e, p, k));
            }
            else
            {
                wf_ke_load(e, m[i].width, dst, BUSTER_WF_EMIT_RBP, p->stack[k] + 8 * (int32_t)part);
            }
        }
        else if (!part_mode && dst != BUSTER_WF_EMIT_NONE && m[i].width == 16u && p->cls[k] == WF_IR_ABI_INT_INT)
        {
            wf_ke_load(e, 16u, dst, BUSTER_WF_EMIT_RBP, -(int32_t)(e->pairs - 16u * k));
        }
    }
}

static void wf_ke_params(WfEmit* e, const WfOptPhysMop* m, uint32_t count, const WfEmitPlaces* p)
{
    if (BUSTER_UNLIKELY(e->b2->has_unpacked_param))
    {
        wf_ke_params_parts_cold(e, m, count, p);
    }
    else
    {
        WfEmitCopies c;
        wf_ke_copies_init(&c);
        for (uint32_t i = 0u; i < count && e->refused == NULL; i += 1u)
        {
            const uint32_t k = (uint32_t)m[i].imm32;
            const int32_t slot = m[i].disp - e->bias;
            const bool in_reg = k < BUSTER_WF_IR_MAX_ARGS && (p->reg[k][0] != BUSTER_WF_EMIT_NONE || p->reg[k][1] != BUSTER_WF_EMIT_NONE);
            if (m[i].op == WF_MOP2_LEA_FRAME && i + 1u < count && m[i + 1u].op == WF_MOP2_SPILL_STORE)
            {
                wf_ke_lea(e, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, slot);
                wf_ke_store(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, m[i + 1u].disp - e->bias);
            }
            else if (m[i].op != WF_MOP2_PARAM_IN)
            {
                // An address that stays in a register: below.
            }
            else if (k >= e->fn->param_count || k >= BUSTER_WF_IR_MAX_ARGS)
            {
                wf_ke_refuse(e, "a parameter has no type");
            }
            else if (m[i].width == 16u && in_reg && p->cls[k] == WF_IR_ABI_INT_INT)
            {
                // An __int128 becomes one vector register, or fills its slot.
                const bool to_reg = m[i].dst_reg != BUSTER_WF_EMIT_NONE;
                const int32_t at = to_reg ? -(int32_t)(e->pairs - 16u * k) : slot;
                wf_ke_store(e, 8u, p->reg[k][0], BUSTER_WF_EMIT_RBP, at);
                wf_ke_store(e, 8u, p->reg[k][1], BUSTER_WF_EMIT_RBP, at + 8);
            }
            else if (m[i].dst_reg != BUSTER_WF_EMIT_NONE)
            {
                const uint8_t dst = m[i].dst_reg & (BUSTER_WF_B2_PHYS_REG_COUNT - 1u);
                c.from[dst] = in_reg ? p->reg[k][0] : BUSTER_WF_EMIT_NONE;
                if (BUSTER_UNLIKELY(m[i].width > 16u))
                {
                    c.kind[dst] = WF_KE_COPY_WIDE;
                    c.width[dst] = m[i].width;
                }
            }
            else if (in_reg)
            {
                const bool agg = (m[i].flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u;
                for (uint32_t part = 0u; part < 2u; part += 1u)
                {
                    if (p->reg[k][part] != BUSTER_WF_EMIT_NONE)
                    {
                        const uint8_t width = agg ? wf_ir_abi_part_bytes(p->cls[k]) : m[i].width;
                        const WfEmitAt to = wf_ke_slot(e, m[i].disp);
                        wf_ke_store(e, width, p->reg[k][part], to.base, to.disp + 8 * (int32_t)part);
                    }
                }
            }
            else if ((m[i].flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u && e->mod->param_tys[e->fn->param_off + k] == WF_IR_TY_AGG)
            {
                // Its address goes to a slot. rax passes nothing, and no parameter is in its register yet.
                wf_ke_lea(e, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, wf_ke_param_at(e, p, k));
                wf_ke_store(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, slot);
            }
            else if (p->cls[k] != WF_IR_ABI_EMPTY)
            {
                const bool agg = (m[i].flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u;
                if (m[i].width > 16u)
                {
                    // Whole, or the first load from the slot would wait for eight small stores.
                    const WfEmitAt to = wf_ke_slot(e, m[i].disp);
                    wf_ke_load(e, m[i].width, e->free_vector, BUSTER_WF_EMIT_RBP, p->stack[k]);
                    wf_ke_store(e, m[i].width, e->free_vector, to.base, to.disp);
                    continue;
                }
                const uint32_t words = agg ? wf_ir_abi_copy_bytes(p->cls[k]) / 8u : m[i].width == 16u ? 2u : 1u;
                const uint32_t size = agg ? wf_ir_aux_hi(e->fn->aux[e->fn->blocks[0].inst_off + k].imm_u64) : 8u * words;
                for (uint32_t w = 0u; w < words && 8u * w < size; w += 1u)
                {
                    wf_ke_load(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, p->stack[k] + 8 * (int32_t)w);
                    wf_ke_store(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, slot + 8 * (int32_t)w);
                }
            }
        }
        wf_ke_copies(e, &c);
        for (uint32_t i = 0u; i < count && e->refused == NULL; i += 1u)
        {
            const uint32_t k = (uint32_t)m[i].imm32;
            const uint8_t dst = m[i].dst_reg;
            if (m[i].op == WF_MOP2_LEA_FRAME && !(i + 1u < count && m[i + 1u].op == WF_MOP2_SPILL_STORE))
            {
                wf_ke_lea(e, dst, BUSTER_WF_EMIT_RBP, m[i].disp - e->bias);
            }
            else if (m[i].op != WF_MOP2_PARAM_IN)
            {
                // It went to its slot above.
            }
            else if (dst != BUSTER_WF_EMIT_NONE && p->reg[k][0] == BUSTER_WF_EMIT_NONE && p->reg[k][1] == BUSTER_WF_EMIT_NONE)
            {
                const bool agg = e->mod->param_tys[e->fn->param_off + k] == WF_IR_TY_AGG;
                if (agg)
                {
                    wf_ke_lea(e, dst, BUSTER_WF_EMIT_RBP, wf_ke_param_at(e, p, k));
                }
                else
                {
                    wf_ke_load(e, m[i].width, dst, BUSTER_WF_EMIT_RBP, p->stack[k]);
                }
            }
            else if (dst != BUSTER_WF_EMIT_NONE && m[i].width == 16u && p->cls[k] == WF_IR_ABI_INT_INT)
            {
                wf_ke_load(e, 16u, dst, BUSTER_WF_EMIT_RBP, -(int32_t)(e->pairs - 16u * k));
            }
        }
    }
}

static void wf_ke_prologue(WfEmit* e)
{
    static const uint16_t push[5] = { 0x5340u, 0x5541u, 0x5641u, 0x5741u, 0x5441u };
    wf_ke_raw(e, UINT64_C(0xE589485540), 5u); // push rbp; mov rbp, rsp
    for (uint32_t k = 0u; k < e->pushes; k += 1u)
    {
        wf_ke_raw(e, push[k], 2u);
    }
    const uint32_t frame = ((e->frame + e->outgoing + 15u) & ~15u) - 8u * e->pushes;
    wf_ke_ri(e, WF_MOP2_SUB_RI, 8u, BUSTER_WF_EMIT_RSP, (int32_t)frame);
    wf_ke_align_stack(e);
    if (e->hidden)
    {
        wf_ke_store(e, 8u, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_EMIT_RBP, -(int32_t)e->hidden_at);
    }
    if (e->variadic)
    {
        // The register save area: the general registers, then the vector ones when the caller says that it used any.
        const int32_t save = -(int32_t)e->save;
        const uint32_t past = wf_ke_new_label(e);
        for (uint32_t k = 0u; k < 6u; k += 1u)
        {
            wf_ke_store(e, 8u, wf_b2_sysv_gpr_args[k], BUSTER_WF_EMIT_RBP, save + 8 * (int32_t)k);
        }
        wf_ke_rr(e, WF_MOP2_TEST_RR, 1u, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RAX);
        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_E, past);
        for (uint32_t k = 0u; k < 8u; k += 1u)
        {
            wf_ke_store(e, 16u, (uint8_t)(BUSTER_WF_B2_XMM_BASE + k), BUSTER_WF_EMIT_RBP, save + 48 + 16 * (int32_t)k);
        }
        wf_ke_place(e, past);
    }
}

static void wf_ke_copy(WfEmit* e, WfOptPhysMop m);
static void wf_ke_memory_call(WfEmit* e, WfOptPhysMop m);

// Lets the operation just emitted make VALUE, which a return takes, in rax at once, if it's one that can, and nothing jumps in behind it. VALUE's register
// is free after that.
static bool wf_ke_returns_it(WfEmit* e, uint8_t value)
{
    bool done = false;
    if (e->op_count > e->placed_at && value != BUSTER_WF_EMIT_RAX)
    {
        WfOptPhysMop* const last = &e->ops[e->op_count - 1];
        const bool whole = last->width == 4 || last->width == 8;
        const bool mine = last->dst_reg == value;
        const bool extends = last->op == WF_MOP2_ZEXT_RR || last->op == WF_MOP2_ZEXT_RM || last->op == WF_MOP2_SEXT_RR || last->op == WF_MOP2_SEXT_RM;
        const bool plain = last->op == WF_MOP2_MOV_RR || last->op == WF_MOP2_MOV_RI32 || last->op == WF_MOP2_LEA_SIB || last->op == WF_MOP2_LOAD || last->op == WF_MOP2_RELOAD_LOAD;
        // What is added may stand in memory, in the frame for one, and a lea has no such form.
        const bool sum = (last->op == WF_MOP2_ADD_RR || last->op == WF_MOP2_ADD_RI) && last->src0_reg == value && (last->flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0;
        if (mine && whole && sum)
        {
            last->src1_reg = last->op == WF_MOP2_ADD_RR ? last->src1_reg : BUSTER_WF_EMIT_NONE;
            last->disp = last->op == WF_MOP2_ADD_RR ? 0 : last->disp;
            last->op = WF_MOP2_LEA_SIB;
            last->flags = 0;
            last->cc_scale = wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(last->disp));
        }
        done = mine && ((whole && (sum || plain)) || extends);
        last->dst_reg = done ? BUSTER_WF_EMIT_RAX : last->dst_reg;
    }
    return done;
}

static void wf_ke_return(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t value = m.src0_reg;
    const uint8_t cls = (uint8_t)m.disp;
    const int32_t at = -(int32_t)e->scratch;
    if (e->hidden)
    {
        // The caller's object takes the value, and rax its address. A call may copy a large one, so the address stays in the
        // frame.
        if (value != BUSTER_WF_EMIT_NONE && m.imm32 != 0)
        {
            wf_ke_move(e, BUSTER_WF_B2_GPR_RSI, value, 8u);
            wf_ke_load(e, 8u, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_EMIT_RBP, -(int32_t)e->hidden_at);
            WfOptPhysMop copy = wf_ke_mop(WF_MOP2_COPY, 0u, BUSTER_WF_B2_XMM_BASE, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI);
            copy.imm32 = m.imm32;
            copy.flags = BUSTER_WF_PMOP_F_HAS_IMM;
            copy.width = wf_b2_copy_piece((uint32_t)m.imm32, wf_ir_abi_align(cls));
            if ((uint32_t)m.imm32 <= BUSTER_WF_B2_SMALL_COPY)
            {
                copy.dst_reg = copy.width == 16u ? copy.dst_reg : BUSTER_WF_EMIT_RAX;
                wf_ke_copy(e, copy);
            }
            else
            {
                copy.op = WF_MOP2_MEMMOVE; // the value may be the caller's object itself
                wf_ke_memory_call(e, copy);
            }
        }
        wf_ke_load(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, -(int32_t)e->hidden_at);
    }
    else if (cls != WF_IR_ABI_NONE)
    {
        if (value != BUSTER_WF_EMIT_NONE && cls == WF_IR_ABI_X87 && (m.flags & BUSTER_WF_PMOP_F_HAS_IMM) == 0u)
        {
            wf_ke_load(e, 16u, BUSTER_WF_B2_XMM_BASE, value, 0);
            wf_ke_store(e, 16u, BUSTER_WF_B2_XMM_BASE, BUSTER_WF_EMIT_RBP, at);
            wf_ke_x87(e, BUSTER_WF_EMIT_FLD_M80, at);
        }
        else if (value != BUSTER_WF_EMIT_NONE)
        {
            const bool regs = (m.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
            const uint8_t pb = wf_ir_abi_part_bytes(cls);
            WfEmitCopies c;
            wf_ke_copies_init(&c);
            uint32_t si = 0u;
            for (uint32_t part = 0u; part < 2u; part += 1u)
            {
                const uint8_t reg = wf_ke_result_reg(cls, part);
                if (reg != BUSTER_WF_EMIT_NONE)
                {
                    if (regs)
                    {
                        const uint8_t src = si == 0u ? value : m.src1_reg;
                        if (src != BUSTER_WF_EMIT_NONE)
                        {
                            c.from[reg] = src;
                            if (BUSTER_UNLIKELY(pb > 16u))
                            {
                                c.kind[reg] = WF_KE_COPY_WIDE;
                                c.width[reg] = pb;
                            }
                            si += 1u;
                        }
                    }
                    else
                    {
                        c.from[reg] = value;
                        c.kind[reg] = WF_KE_COPY_LOAD;
                        c.width[reg] = pb;
                        c.at[reg] = 8 * (int32_t)part;
                    }
                }
            }
            wf_ke_copies(e, &c);
        }
    }
    else if (value != BUSTER_WF_EMIT_NONE && (m.cc_scale & (BUSTER_WF_B2_RESULT_X87 | BUSTER_WF_B2_RESULT_PAIR)) != 0u)
    {
        wf_ke_store(e, 16u, value, BUSTER_WF_EMIT_RBP, at);
        if ((m.cc_scale & BUSTER_WF_B2_RESULT_X87) != 0u)
        {
            wf_ke_x87(e, BUSTER_WF_EMIT_FLD_M80, at);
        }
        else
        {
            wf_ke_load(e, 8u, BUSTER_WF_EMIT_RAX, BUSTER_WF_EMIT_RBP, at);
            wf_ke_load(e, 8u, BUSTER_WF_B2_GPR_RDX, BUSTER_WF_EMIT_RBP, at + 8);
        }
    }
    else if (value < BUSTER_WF_B2_XMM_BASE && m.width < 4u)
    {
        wf_ke_extend(e, BUSTER_WF_EMIT_RAX, value, m.width, (m.cc_scale & BUSTER_WF_B2_ARG_SIGNED) != 0u);
    }
    else if (value != BUSTER_WF_EMIT_NONE && !(value < BUSTER_WF_B2_XMM_BASE && wf_ke_returns_it(e, value)))
    {
        wf_ke_move(e, value < BUSTER_WF_B2_XMM_BASE ? BUSTER_WF_EMIT_RAX : (uint8_t)BUSTER_WF_B2_XMM_BASE, value, m.width > 16u ? m.width : 8u);
    }
    // A wide result's upper half is the caller's.
    wf_ke_clean_uppers(e, m.width <= 16u && cls != WF_IR_ABI_VEC32 && cls != WF_IR_ABI_VEC64);
    for (uint32_t k = 0u; k < e->pushes; k += 1u)
    {
        if (((e->callee_mask >> wf_b2_saved_gprs[k]) & 1u) != 0u)
        {
            wf_ke_load(e, 8u, wf_b2_saved_gprs[k], BUSTER_WF_EMIT_RBP, -8 * (int32_t)(k + 1u));
        }
    }
    wf_ke_rr(e, WF_MACH_LEAVE, 0u, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    wf_ke_note_eh(e, WF_EMIT_EH_RET, 0u, 0u);
    wf_ke_rr(e, WF_MOP2_RET, 0u, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
}

// ---------------------------------------------------------------------------
// Memory
// ---------------------------------------------------------------------------

// COPY: at most BUSTER_WF_B2_SMALL_COPY bytes in the widest pieces that fit, the last one overlapping the one before it.
static void wf_ke_copy(WfEmit* e, WfOptPhysMop m)
{
    const bool frame = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    const bool outgoing = (m.cc_scale & BUSTER_WF_B2_OUTGOING) != 0u;
    const uint8_t to = frame ? BUSTER_WF_EMIT_RBP : outgoing ? BUSTER_WF_EMIT_RSP : m.src0_reg;
    const int32_t base = frame ? m.disp - e->bias : outgoing ? m.disp : 0;
    const uint32_t bytes = wf_b2_copy_frame_bytes(m.cc_scale);
    const bool source = bytes != 0u;
    const uint8_t src = source ? BUSTER_WF_EMIT_RBP : m.src1_reg;
    const int32_t start = source ? m.imm32 - e->bias : 0;
    const uint32_t count = source ? bytes : (uint32_t)m.imm32;
    for (uint32_t at = 0u; at < count;)
    {
        const uint32_t left = count - at;
        uint32_t piece = m.width == 16u ? 4u : 1u; // a vector register moves 4 bytes or more
        while (piece < m.width && piece < left && piece * 2u <= count)
        {
            piece *= 2u;
        }
        const uint32_t from = piece > left ? count - piece : at;
        wf_ke_load(e, (uint8_t)piece, m.dst_reg, src, start + (int32_t)from);
        wf_ke_store(e, (uint8_t)piece, m.dst_reg, to, base + (int32_t)from);
        at = from + piece;
    }
}

static void wf_ke_fill(WfEmit* e, WfOptPhysMop m)
{
    const uint32_t count = (uint32_t)m.imm32;
    const bool frame = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    const uint32_t byte = frame ? m.cc_scale : (uint32_t)m.disp & 0xFFu;
    const uint8_t dest = frame ? BUSTER_WF_EMIT_RBP : m.src0_reg;
    const int32_t base = frame ? m.disp - e->bias : 0;
    const uint32_t most = byte == 0u || byte == 0xFFu ? 8u : 4u; // an 8-byte store sign-extends its constant
    for (uint32_t at = 0u; at < count;)
    {
        const uint32_t left = count - at;
        uint32_t piece = 1u;
        while (piece < most && piece < left && piece * 2u <= count)
        {
            piece *= 2u;
        }
        const uint32_t to = piece > left ? count - piece : at;
        const uint32_t pattern = byte * (piece == 1u ? 1u : piece == 2u ? 0x101u : 0x1010101u);
        wf_ke_store_imm(e, (uint8_t)piece, (int32_t)pattern, dest, base + (int32_t)to);
        at = to + piece;
    }
}

// MEMCPY, MEMMOVE and MEMSET as calls. K-RA treats them as such, so every register a call may change is free.
static void wf_ke_memory_call(WfEmit* e, WfOptPhysMop m)
{
    WfEmitCopies c;
    wf_ke_copies_init(&c);
    const bool frame = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    const bool outgoing = m.cc_scale == BUSTER_WF_B2_OUTGOING;
    c.from[BUSTER_WF_B2_GPR_RDI] = frame ? BUSTER_WF_EMIT_NONE : m.src0_reg;
    c.from[BUSTER_WF_B2_GPR_RSI] = m.src1_reg;
    c.from[BUSTER_WF_B2_GPR_RDX] = m.idx_reg;
    wf_ke_copies(e, &c);
    if (frame)
    {
        wf_ke_lea(e, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_EMIT_RBP, m.disp - e->bias);
    }
    else if (outgoing)
    {
        wf_ke_lea(e, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_EMIT_RSP, m.disp);
    }
    if ((m.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
    {
        wf_ke_const(e, BUSTER_WF_B2_GPR_RDX, (uint32_t)m.imm32, 4u);
    }
    wf_ke_call(e, BUSTER_WF_EMIT_SYM_HELPER + (uint32_t)(m.op - WF_MOP2_MEMCPY));
}

// OPCODE [BASE], REG after PREFIX, or none when that is 0, WIDTH bytes wide; the opcode's bytes in order from the low one.
static void wf_ke_on_memory(WfEmit* e, uint8_t prefix, uint32_t opcode, uint32_t opcode_bytes, uint8_t reg, uint8_t base, uint8_t width)
{
    uint8_t b[16] = { 0u };
    uint64_t bytes = 0u;
    uint32_t n = 0u;
    if (prefix != 0u)
    {
        b[n++] = prefix;
    }
    if (width == 2u)
    {
        b[n++] = 0x66u;
    }
    const uint8_t rex = (uint8_t)(0x40u | (width == 8u ? 8u : 0u) | ((reg >> 3) << 2) | (base >> 3));
    if (rex != 0x40u || width == 1u)
    {
        b[n++] = rex;
    }
    for (uint32_t i = 0u; i < opcode_bytes; i += 1u)
    {
        b[n++] = (uint8_t)(opcode >> (8u * i));
    }
    const uint32_t low = base & 7u;
    const bool needs_disp = low == BUSTER_WF_EMIT_RBP;
    b[n++] = (uint8_t)((needs_disp ? 0x40u : 0u) | ((reg & 7u) << 3) | low);
    if (low == BUSTER_WF_EMIT_RSP)
    {
        b[n++] = 0x24u;
    }
    if (needs_disp)
    {
        b[n++] = 0u;
    }
    memcpy(&bytes, b, 8u);
    e->raw_regs |= (UINT32_C(1) << reg) | (UINT32_C(1) << base);
    wf_ke_raw(e, bytes, (uint8_t)n);
}

// The same with a lock prefix.
static void wf_ke_locked(WfEmit* e, uint32_t opcode, uint32_t opcode_bytes, uint8_t reg, uint8_t base, uint8_t width)
{
    wf_ke_on_memory(e, 0xF0u, opcode, opcode_bytes, reg, base, width);
}

// PREFIX, or none when that is 0, then 0F OPCODE REG, RM between general registers.
static void wf_ke_between(WfEmit* e, uint8_t prefix, uint8_t opcode, uint8_t width, uint8_t reg, uint8_t rm)
{
    const uint32_t rex = 0x40u | (width == 8u ? 8u : 0u) | ((uint32_t)(reg >> 3) << 2) | (uint32_t)(rm >> 3);
    const uint32_t modrm = 0xC0u | ((uint32_t)(reg & 7u) << 3) | (uint32_t)(rm & 7u);
    uint64_t bytes = 0x0Fu | ((uint32_t)opcode << 8) | (modrm << 16);
    uint8_t n = 3u;
    if (rex != 0x40u)
    {
        bytes = rex | (bytes << 8);
        n += 1u;
    }
    if (prefix != 0u)
    {
        bytes = prefix | (bytes << 8);
        n += 1u;
    }
    e->raw_regs |= (UINT32_C(1) << reg) | (UINT32_C(1) << rm);
    wf_ke_raw(e, bytes, n);
}

// DST = SRC's bits below COUNT's low byte.
static void wf_ke_bzhi(WfEmit* e, uint8_t width, uint8_t dst, uint8_t src, uint8_t count)
{
    const uint64_t first = (dst < 8u ? 0x80u : 0u) | 0x40u | (src < 8u ? 0x20u : 0u) | 2u;
    const uint64_t second = (width == 8u ? 0x80u : 0u) | ((uint32_t)(~count & 15u) << 3);
    const uint64_t modrm = 0xC0u | ((uint32_t)(dst & 7u) << 3) | (uint32_t)(src & 7u);
    e->raw_regs |= (UINT32_C(1) << dst) | (UINT32_C(1) << src) | (UINT32_C(1) << count);
    wf_ke_raw(e, 0xC4u | (first << 8) | (second << 16) | (UINT64_C(0xF5) << 24) | (modrm << 32), 5u);
}

static void wf_ke_thread_pointer(WfEmit* e, uint8_t dst);

// An instruction that C has no operator for.
static void wf_ke_x86(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t w = m.width;
    switch ((enum WfOptX86)m.imm32)
    {
        // With the prefix, a processor that has tzcnt runs that, and an older one bsf: they agree but for zero.
        case WF_X86_BSF:
        case WF_X86_TZCNT:
            wf_ke_between(e, 0xF3u, 0xBCu, w, m.dst_reg, m.src0_reg);
            break;
        case WF_X86_BSR:
            wf_ke_between(e, 0u, 0xBDu, w, m.dst_reg, m.src0_reg);
            break;
        case WF_X86_LZCNT:
            wf_ke_between(e, 0xF3u, 0xBDu, w, m.dst_reg, m.src0_reg);
            break;
        case WF_X86_POPCNT:
            wf_ke_between(e, 0xF3u, 0xB8u, w, m.dst_reg, m.src0_reg);
            break;
        case WF_X86_BSWAP:
            wf_ke_move(e, m.dst_reg, m.src0_reg, w);
            e->raw_regs |= UINT32_C(1) << m.dst_reg;
            wf_ke_raw(e, 0x40u | (w == 8u ? 8u : 0u) | (uint32_t)(m.dst_reg >> 3) | (0x0Fu << 8) | ((0xC8u | (uint32_t)(m.dst_reg & 7u)) << 16), 3u);
            break;
        case WF_X86_BZHI:
            wf_ke_bzhi(e, w, m.dst_reg, m.src0_reg, m.src1_reg);
            break;
        case WF_X86_PREFETCHNTA:
        case WF_X86_PREFETCHT0:
        case WF_X86_PREFETCHT1:
        case WF_X86_PREFETCHT2:
        {
            const uint8_t level = m.imm32 == WF_X86_PREFETCHNTA ? 0u : (uint8_t)(1 + WF_X86_PREFETCHT0 - m.imm32);
            wf_ke_on_memory(e, 0u, 0x180Fu, 2u, level, m.src0_reg, 4u);
            break;
        }
        case WF_X86_KEEP:
            break;
        case WF_X86_FS0:
            e->raw_regs |= UINT32_C(1) << m.dst_reg;
            wf_ke_thread_pointer(e, m.dst_reg);
            break;
        case WF_X86_SQRT:
            wf_ke_between(e, w == 4u ? 0xF3u : 0xF2u, 0x51u, 4u, m.dst_reg - BUSTER_WF_B2_XMM_BASE, m.src0_reg - BUSTER_WF_B2_XMM_BASE);
            break;
        case WF_X86_CVTSS2SI:
        case WF_X86_CVTSD2SI:
            wf_ke_between(e, m.imm32 == WF_X86_CVTSS2SI ? 0xF3u : 0xF2u, 0x2Du, 8u, m.dst_reg, m.src0_reg - BUSTER_WF_B2_XMM_BASE);
            break;
        case WF_X86_CPUID:
        case WF_X86_XGETBV:
        case WF_X86_CMPXCHG16B:
        case WF_X86_SHA256RNDS2:
        case WF_X86_VPCMPUB:
        case WF_X86_VPERMI2B:
        case WF_X86_VMOVDQU8:
        case WF_X86_PAUSE:
        case WF_X86_HLT:
        case WF_X86_COUNT:
            wf_ke_refuse(e, "an instruction that the scalar path doesn't have");
            break;
    }
}

// Vector operation WHAT as the encoder's own instruction, which writes to any register: on more than 16 bytes, or where baseline x86-64
// has none. It has the length of its longest vector. An integer that is repeated goes to the result's register first if the target can't do both
// at once. Those that write over an operand have a form for each that comes first (wf_ir_vec_place), and take the others in their order.
static BUSTER_B2_OUTLINE void wf_ke_vec_own(WfEmit* e, uint32_t what, WfOptPhysMop m)
{
    _Static_assert(WF_VI_MADD231_PS - WF_VI_MADD213_PS == 8 && WF_VI_NMSUB231_PD - WF_VI_NMSUB213_PD == 8, "the fused forms have one order");
    _Static_assert(WF_VI_PERM2I_B - WF_VI_PERM2T_B == 4 && WF_VI_PERM2I_Q - WF_VI_PERM2T_Q == 4, "and so have the permutes'");
    const int32_t imm = (int32_t)wf_ir_vec_imm((uint32_t)m.imm32);
    const uint64_t isa = e->fn->isa;
    const uint8_t shape = wf_ir_vec_shapes[what];
    const bool half = shape == WF_VEC_SHAPE_HALF;
    const bool over = wf_ir_vec_overwrites(what);
    const uint8_t longest = m.cc_scale > m.width ? m.cc_scale : m.width;
    uint32_t vi = wf_vi_for_vec(what, longest);
    vi += shape == WF_VEC_SHAPE_FUSED && imm == 2 ? 8u : shape == WF_VEC_SHAPE_PERM2 && imm == 1 ? 4u : 0u;
    if (vi == WF_VI_NONE)
    {
        wf_ke_refuse(e, "a vector operation that has no form of this width");
    }
    else if (over && (m.dst_reg != m.src0_reg || imm > (shape == WF_VEC_SHAPE_FUSED ? 2 : 1)))
    {
        wf_ke_refuse(e, "a vector operation that does not write over its first operand");
    }
    else if (half && imm == 0)
    {
        wf_ke_vector(e, WF_VI_MOV_Q, m.width, m.dst_reg, m.src0_reg, BUSTER_WF_EMIT_NONE);
    }
    else
    {
        if (wf_vi_repeat_low(vi) != vi && !wf_vi_has(vi, m.width, isa))
        {
            wf_ke_vector(e, vi == WF_VI_REPEAT_GQ ? WF_VI_FROM_GQ : WF_VI_FROM_GD, 16u, m.dst_reg, m.src0_reg, BUSTER_WF_EMIT_NONE);
            m.src0_reg = m.dst_reg;
            vi = wf_vi_repeat_low(vi);
        }
        m.op = wf_vi_op(vi);
        m.cc_scale = wf_vi_cs(vi);
        m.width = longest;
        m.flags = 0u;
        m.disp = shape == WF_VEC_SHAPE_JOIN ? 1 : wf_ir_vec_last_imm(what) != 0u ? imm : 0; // a second half goes to the upper one
        m.imm32 = 0;
        wf_ke_push(e, m);
    }
}

// VALUE's low WIDTH bytes in mask register REG: no bit and every bit without memory, the rest from the function's constants. No flag changes.
static BUSTER_B2_OUTLINE void wf_ke_mask_const(WfEmit* e, uint8_t reg, uint64_t value, uint8_t width)
{
    const uint64_t every = UINT64_MAX >> (64u - 8u * width);
    const uint64_t bits = value & every;
    if (bits == 0u || bits == every)
    {
        wf_ke_vector(e, bits == 0u ? WF_VI_K_XOR : WF_VI_K_XNOR, width, reg, reg, reg);
    }
    else
    {
        WfOptPhysMop m = wf_ke_mop(wf_vi_op(WF_VI_K_MOV), width, reg, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
        m.cc_scale = wf_vi_cs(WF_VI_K_MOV);
        m.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
        m.disp = wf_ke_pool(e, bits, 0u);
        m.imm32 = (int32_t)BUSTER_WF_EMIT_SYM_CONSTS;
        wf_ke_push(e, m);
    }
}

// k7 = the mask of the gather or scatter behind it: a constant, one in its spill slot, or a register.
static BUSTER_B2_OUTLINE void wf_ke_mask_in(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t k7 = BUSTER_WF_B2_KMASK_IN;
    if ((m.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
    {
        wf_ke_mask_const(e, k7, wf_ir_aux_pack((uint32_t)m.disp, (uint32_t)m.imm32), m.width);
    }
    else if ((m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
    {
        const WfEmitAt slot = wf_ke_slot(e, m.disp);
        wf_ke_load(e, m.width, k7, slot.base, slot.disp);
    }
    else
    {
        wf_ke_move(e, k7, m.src1_reg, m.width);
    }
}

// The bits of cc_scale for lane mask REG, or none for no mask.
static uint8_t wf_ke_lanes(WfEmit* e, uint8_t reg)
{
    if (reg != BUSTER_WF_EMIT_NONE && (!wf_ke_is_mask(reg) || reg == BUSTER_WF_B2_KMASK_BASE))
    {
        wf_ke_refuse(e, "a lane mask in a register that can't be one");
    }
    return reg != BUSTER_WF_EMIT_NONE ? (uint8_t)((reg - BUSTER_WF_B2_KMASK_BASE) & BUSTER_WF_VI_CS_MASK) : 0u;
}

// Vector operation WHAT on memory: one instruction, and for a gather the zeros that it leaves in the other lanes. Its length is that of the longer
// one of the index and the data. A place in the frame gets rbp as its base, since an index can stand beside a register alone.
static BUSTER_B2_OUTLINE void wf_ke_vec_access(WfEmit* e, uint32_t what, WfOptPhysMop m)
{
    const uint8_t shape = wf_ir_vec_shapes[what];
    const uint32_t vi = wf_vi_of_vec[what];
    const bool indexed = shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER;
    const bool frame = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    const uint8_t mask = indexed ? (uint8_t)BUSTER_WF_B2_KMASK_IN : m.idx_reg;
    const uint8_t scale = indexed ? (uint8_t)(wf_ir_vec_imm((uint32_t)m.imm32) << 4) : (uint8_t)(m.cc_scale & BUSTER_WF_VI_CS_SCALE);
    if (shape == WF_VEC_SHAPE_GATHER)
    {
        if (m.dst_reg == m.src1_reg)
        {
            wf_ke_refuse(e, "a gather into its index's register");
        }
        wf_ke_vector(e, WF_VI_XOR_D, 16u, m.dst_reg, m.dst_reg, m.dst_reg);
    }
    m.op = wf_vi_op(vi);
    m.width = indexed && m.cc_scale > m.width ? m.cc_scale : m.width;
    m.cc_scale = (uint8_t)(wf_vi_cs(vi) | scale | wf_ke_lanes(e, mask) | (shape == WF_VEC_SHAPE_LOAD && mask != BUSTER_WF_EMIT_NONE ? BUSTER_WF_VI_CS_ZERO : 0u));
    m.src0_reg = frame ? (uint8_t)BUSTER_WF_EMIT_RBP : m.src0_reg;
    m.disp = frame ? m.disp - e->bias : m.disp;
    m.idx_reg = shape == WF_VEC_SHAPE_STORE ? m.src1_reg : shape == WF_VEC_SHAPE_SCATTER ? m.idx_reg : (uint8_t)BUSTER_WF_EMIT_NONE;
    m.src1_reg = shape == WF_VEC_SHAPE_STORE ? (uint8_t)BUSTER_WF_EMIT_NONE : m.src1_reg;
    m.flags = BUSTER_WF_PMOP_F_HAS_MEM;
    m.imm32 = 0;
    wf_ke_push(e, m);
}

// Vector operation WHAT with a mask, one instruction. cc_scale has the first operand's bytes. A mask gets another size by a move of that:
// whatever writes a mask register clears the bits above, so those above a smaller mask are 0 already.
static BUSTER_B2_OUTLINE void wf_ke_vec_mask(WfEmit* e, uint32_t what, WfOptPhysMop m)
{
    const uint8_t shape = wf_ir_vec_shapes[what];
    const uint8_t from = m.cc_scale;
    const bool packs = shape == WF_VEC_SHAPE_PACK;
    const uint8_t mask = packs ? m.src1_reg : m.idx_reg;
    uint32_t vi = wf_vi_of_vec[what];
    if (shape == WF_VEC_SHAPE_CMP)
    {
        m.width = from;
    }
    else if (shape == WF_VEC_SHAPE_KTEST && m.src1_reg == BUSTER_WF_EMIT_NONE)
    {
        // Every bit of the type is active: ZF and CF of the mask itself.
        vi = WF_VI_K_ORTEST;
        m.src1_reg = m.src0_reg;
    }
    else if (packs)
    {
        m.src1_reg = BUSTER_WF_EMIT_NONE;
    }
    m.op = wf_vi_op(vi);
    m.cc_scale = (uint8_t)(wf_vi_cs(vi) | wf_ke_lanes(e, mask) | (packs ? BUSTER_WF_VI_CS_ZERO : 0u));
    m.idx_reg = BUSTER_WF_EMIT_NONE;
    m.flags = 0u;
    m.disp = wf_ir_vec_last_imm(what) != 0u ? (int32_t)wf_ir_vec_imm((uint32_t)m.imm32) : 0;
    m.imm32 = 0;
    wf_ke_push(e, m);
}

// A vector operation: one instruction, or a move between registers for a floating point value that stays in one.
static void wf_ke_vec(WfEmit* e, WfOptPhysMop m)
{
    const uint32_t what = wf_ir_vec_what((uint32_t)m.imm32);
    const int32_t imm = wf_ir_vec_last_imm(what) != 0u ? (int32_t)wf_ir_vec_imm((uint32_t)m.imm32) : -1;
    const uint32_t sse = what < WF_VEC_COUNT && m.width <= 16u ? wf_ir_vec_sse[what] : 0u;
    const uint8_t prefix = (uint8_t)(sse >> 16);
    const uint8_t map = (uint8_t)(sse >> 8);
    if (what >= WF_VEC_COUNT)
    {
        wf_ke_refuse(e, "an unknown vector operation");
    }
    else if (wf_ir_vec_is_memory(what))
    {
        wf_ke_vec_access(e, what, m);
    }
    else if (sse == 0u && wf_ir_vec_shapes[what] >= WF_VEC_SHAPE_CMP)
    {
        wf_ke_vec_mask(e, what, m);
    }
    else if (sse == 0u)
    {
        wf_ke_vec_own(e, what, m);
    }
    else if (what == WF_VEC_FROM_INT)
    {
        wf_ke_sse_map(e, 0x66u, 0u, 0x6Eu, m.dst_reg, m.src0_reg, m.cc_scale == 8u, -1); // movd or movq
    }
    else if (what == WF_VEC_TO_INT)
    {
        wf_ke_sse_map(e, 0x66u, 0u, 0x7Eu, m.src0_reg, m.dst_reg, m.width == 8u, -1);
    }
    else if (what == WF_VEC_FROM_FP || what == WF_VEC_TO_FP)
    {
        wf_ke_move(e, m.dst_reg, m.src0_reg, 16u);
    }
    else if (what == WF_VEC_PSHUFD || what == WF_VEC_PMOVMSKB)
    {
        wf_ke_sse_map(e, prefix, map, (uint8_t)sse, m.dst_reg, m.src0_reg, false, imm);
    }
    else if (m.dst_reg != m.src0_reg)
    {
        wf_ke_refuse(e, "a vector operation that does not write over its first operand");
    }
    else if (wf_ir_vec_shapes[what] == WF_VEC_SHAPE_SHIFT && (m.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
    {
        // SSE2 immediate vector shifts: 66 0F 71/72/73 with /6 (psll), /2 (psrl), /4 (psra) and imm8.
        _Static_assert(WF_VEC_PSLLW < WF_VEC_PSLLQ && WF_VEC_PSLLQ < WF_VEC_PSRLW && WF_VEC_PSRLQ < WF_VEC_PSRAW,
                       "vector shift enum order matches /6, /2, /4 extension selection");
        const uint8_t op = (uint8_t)(0x71u + ((uint32_t)__builtin_ctz(wf_ir_vec_lanes[what]) - 1u));
        const uint8_t ext = what <= WF_VEC_PSLLQ ? 6u : what <= WF_VEC_PSRLQ ? 2u : 4u;
        wf_ke_sse_map(e, 0x66u, 0u, op, (uint8_t)(BUSTER_WF_B2_XMM_BASE + ext), m.dst_reg, false,
                      (int32_t)wf_ir_vec_imm((uint32_t)m.imm32));
    }
    else
    {
        wf_ke_sse_map(e, prefix, map, (uint8_t)sse, m.dst_reg, m.src1_reg, false, imm);
    }
}

// zmm(16 + K) = the 64 bytes at the address in BASE, rax, rcx or rdx, by four loads. Copies of an aggregate store 16 bytes at a
// time, and one load of all 64 would wait until those stores have left the store buffer.
static void wf_ke_wide_load(WfEmit* e, uint32_t k, uint8_t base)
{
    const uint64_t modrm = ((uint64_t)k << 3) | base;
    wf_ke_raw(e, UINT64_C(0x006F087FE162) | (modrm << 40), 6u); // vmovdqu8 xmm, [base]
    for (uint32_t part = 1u; part < 4u; part += 1u)
    {
        // vinserti32x4 zmm, zmm, [base + 16 * part], part
        const uint64_t second = 0x7Du - 8u * k;
        wf_ke_raw(e, UINT64_C(0x384000E362) | (second << 16) | ((modrm | 0x40u) << 40) | ((uint64_t)part << 48) | ((uint64_t)part << 56), 8u);
    }
}

// An instruction of AVX-512 on 64 bytes, whose operands the block at AT points to. zmm16 to zmm18 and k1 hold nothing here, since
// this is a call to K-RA, and the first sixteen registers keep their high halves clean.
static void wf_ke_x86_wide(WfEmit* e, uint32_t what, uint32_t imm, uint8_t at)
{
    const uint8_t rax = BUSTER_WF_EMIT_RAX;
    const uint8_t rcx = BUSTER_WF_B2_GPR_RCX;
    const uint8_t rdx = BUSTER_WF_B2_GPR_RDX;
    wf_ke_load(e, 8u, rax, at, 0);
    wf_ke_load(e, 8u, rcx, at, 8);
    if (what == WF_X86_VPCMPUB)
    {
        wf_ke_wide_load(e, 0u, rax);
        wf_ke_wide_load(e, 1u, rcx);
        wf_ke_raw(e, UINT64_C(0xC93E407DB362) | ((uint64_t)imm << 48), 7u); // vpcmpub k1, zmm16, zmm17, imm
        wf_ke_raw(e, UINT64_C(0xC193FBE1C4), 5u);                           // kmovq rax, k1
        wf_ke_store(e, 8u, rax, at, 0);
    }
    else
    {
        wf_ke_load(e, 8u, rdx, at, 16);
        if (what == WF_X86_VPERMI2B)
        {
            wf_ke_wide_load(e, 0u, rax);
            wf_ke_wide_load(e, 1u, rcx);
            wf_ke_wide_load(e, 2u, rdx);
            wf_ke_raw(e, UINT64_C(0xC2754075A262), 6u); // vpermi2b zmm16, zmm17, zmm18
        }
        else
        {
            wf_ke_raw(e, UINT64_C(0xC892FBE1C4), 5u); // kmovq k1, rax
            wf_ke_wide_load(e, 0u, rdx);
            wf_ke_raw(e, UINT64_C(0x016F497FE162), 6u); // vmovdqu8 zmm16 {k1}, [rcx], which doesn't read the rest
        }
        wf_ke_load(e, 8u, rax, at, 24);
        wf_ke_raw(e, UINT64_C(0x007F487FE162), 6u); // vmovdqu8 [rax], zmm16
    }
}

// An instruction whose registers are fixed. K-RA treats it as a call, so every register a call may change is free, and rbx is put
// back.
static void wf_ke_x86_sys(WfEmit* e, WfOptPhysMop m)
{
    const uint32_t what = wf_ir_vec_what((uint32_t)m.imm32);
    const uint8_t at = BUSTER_WF_B2_GPR_R8;
    const uint8_t kept = BUSTER_WF_B2_GPR_R9;
    wf_ke_move(e, at, m.src0_reg, 8u);
    if (what == WF_X86_CPUID)
    {
        wf_ke_load(e, 4u, BUSTER_WF_EMIT_RAX, at, 0);
        wf_ke_load(e, 4u, BUSTER_WF_B2_GPR_RCX, at, 8);
        wf_ke_move(e, kept, BUSTER_WF_B2_GPR_RBX, 8u);
        if (e->pushes == 0u)
        {
            wf_ke_note_eh(e, WF_EMIT_EH_REG_IN_REG, BUSTER_WF_B2_GPR_RBX, kept);
        }
        wf_ke_raw(e, 0xA20Fu, 2u);
        wf_ke_store(e, 4u, BUSTER_WF_B2_GPR_RBX, at, 4);
        wf_ke_store(e, 4u, BUSTER_WF_B2_GPR_RCX, at, 8);
        wf_ke_store(e, 4u, BUSTER_WF_B2_GPR_RDX, at, 12);
        wf_ke_move(e, BUSTER_WF_B2_GPR_RBX, kept, 8u);
        if (e->pushes == 0u)
        {
            wf_ke_note_eh(e, WF_EMIT_EH_REG_RESTORE, BUSTER_WF_B2_GPR_RBX, 0u);
        }
        wf_ke_store(e, 4u, BUSTER_WF_EMIT_RAX, at, 0);
    }
    else if (what == WF_X86_CMPXCHG16B)
    {
        const uint8_t object = BUSTER_WF_B2_GPR_R10;
        wf_ke_load(e, 8u, BUSTER_WF_EMIT_RAX, at, 0);
        wf_ke_load(e, 8u, BUSTER_WF_B2_GPR_RDX, at, 8);
        wf_ke_load(e, 8u, BUSTER_WF_B2_GPR_RCX, at, 24);
        wf_ke_load(e, 8u, object, at, 32);
        wf_ke_move(e, kept, BUSTER_WF_B2_GPR_RBX, 8u);
        if (e->pushes == 0u)
        {
            wf_ke_note_eh(e, WF_EMIT_EH_REG_IN_REG, BUSTER_WF_B2_GPR_RBX, kept);
        }
        wf_ke_load(e, 8u, BUSTER_WF_B2_GPR_RBX, at, 16);
        wf_ke_locked(e, 0xC70Fu, 2u, 1u, object, 8u);
        wf_ke_store(e, 8u, BUSTER_WF_B2_GPR_RDX, at, 8);
        wf_ke_move(e, BUSTER_WF_B2_GPR_RBX, kept, 8u);
        if (e->pushes == 0u)
        {
            wf_ke_note_eh(e, WF_EMIT_EH_REG_RESTORE, BUSTER_WF_B2_GPR_RBX, 0u);
        }
        wf_ke_store(e, 8u, BUSTER_WF_EMIT_RAX, at, 0);
    }
    else if (what == WF_X86_SHA256RNDS2)
    {
        const uint8_t xmm0 = BUSTER_WF_B2_XMM_BASE;
        wf_ke_load(e, 16u, xmm0 + 1u, at, 0);
        wf_ke_load(e, 16u, xmm0 + 2u, at, 16);
        wf_ke_load(e, 16u, xmm0, at, 32);
        wf_ke_raw(e, 0xCACB380Fu, 4u); // sha256rnds2 xmm1, xmm2
        wf_ke_store(e, 16u, xmm0 + 1u, at, 0);
    }
    else if (what >= WF_X86_VPCMPUB && what <= WF_X86_VMOVDQU8)
    {
        wf_ke_x86_wide(e, what, wf_ir_vec_imm((uint32_t)m.imm32), at);
    }
    else
    {
        wf_ke_load(e, 4u, BUSTER_WF_B2_GPR_RCX, at, 0);
        wf_ke_raw(e, 0xD0010Fu, 3u);
        wf_ke_store(e, 4u, BUSTER_WF_B2_GPR_RDX, at, 4);
        wf_ke_store(e, 4u, BUSTER_WF_EMIT_RAX, at, 0);
    }
}

// The byte form of an operation has the opcode before the wider forms'.
static uint32_t wf_ke_opcode(uint32_t escape, uint32_t opcode, uint8_t width)
{
    const uint32_t op = width == 1u ? opcode - 1u : opcode;
    return escape != 0u ? escape | (op << 8) : op;
}

static void wf_ke_rmw(WfEmit* e, WfOptPhysMop m)
{
    static const uint8_t alu[WF_IR_RMW_COUNT] = {
        [WF_IR_RMW_AND] = WF_MOP2_AND_RR, [WF_IR_RMW_OR] = WF_MOP2_OR_RR,
        [WF_IR_RMW_XOR] = WF_MOP2_XOR_RR, [WF_IR_RMW_NAND] = WF_MOP2_AND_RR,
    };
    // What `lock` takes with a register, for a result that nobody reads: the operands stay where they are.
    static const uint8_t plain[WF_IR_RMW_COUNT] = {
        [WF_IR_RMW_ADD] = 0x01u, [WF_IR_RMW_SUB] = 0x29u, [WF_IR_RMW_AND] = 0x21u, [WF_IR_RMW_OR] = 0x09u, [WF_IR_RMW_XOR] = 0x31u,
    };
    const uint32_t kind = (uint32_t)m.imm32;
    const uint8_t w = m.width;
    const uint8_t at = BUSTER_WF_B2_GPR_R8;
    const uint8_t value = BUSTER_WF_B2_GPR_R9;
    const uint8_t next = BUSTER_WF_B2_GPR_R10;
    const bool unread = m.dst_reg == BUSTER_WF_EMIT_NONE && kind < WF_IR_RMW_COUNT && plain[kind] != 0u;
    uint8_t old = value;
    WfEmitCopies c;
    wf_ke_copies_init(&c);
    c.from[at] = unread ? (uint8_t)BUSTER_WF_EMIT_NONE : m.src0_reg;
    c.from[value] = unread ? (uint8_t)BUSTER_WF_EMIT_NONE : m.src1_reg;
    wf_ke_copies(e, &c);
    if (unread)
    {
        wf_ke_locked(e, wf_ke_opcode(0u, plain[kind], w), 1u, m.src1_reg, m.src0_reg, w);
    }
    else if (kind == WF_IR_RMW_XCHG)
    {
        wf_ke_on_memory(e, 0u, wf_ke_opcode(0u, 0x87u, w), 1u, value, at, w); // xchg locks by itself
    }
    else if (kind == WF_IR_RMW_ADD || kind == WF_IR_RMW_SUB)
    {
        if (kind == WF_IR_RMW_SUB)
        {
            wf_ke_rr(e, WF_MOP2_NEG, w, value, value, BUSTER_WF_EMIT_NONE);
        }
        wf_ke_locked(e, wf_ke_opcode(0x0Fu, 0xC1u, w), 2u, value, at, w);
    }
    else if (kind < WF_IR_RMW_COUNT)
    {
        const uint32_t again = wf_ke_new_label(e);
        old = BUSTER_WF_EMIT_RAX;
        wf_ke_load(e, w, old, at, 0);
        wf_ke_place(e, again);
        wf_ke_move(e, next, old, 8u);
        wf_ke_rr(e, alu[kind], w, next, next, value);
        if (kind == WF_IR_RMW_NAND)
        {
            wf_ke_rr(e, WF_MOP2_NOT, w, next, next, BUSTER_WF_EMIT_NONE);
        }
        wf_ke_locked(e, wf_ke_opcode(0x0Fu, 0xB1u, w), 2u, next, at, w);
        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_NE, again);
    }
    else
    {
        wf_ke_refuse(e, "an unknown atomic operation");
    }
    if (m.dst_reg != BUSTER_WF_EMIT_NONE)
    {
        wf_ke_move(e, m.dst_reg, old, 8u);
    }
}

// K-RA keeps the address and the new value out of rax.
static void wf_ke_cas(WfEmit* e, WfOptPhysMop m)
{
    wf_ke_move(e, BUSTER_WF_EMIT_RAX, m.src1_reg, 8u);
    wf_ke_locked(e, wf_ke_opcode(0x0Fu, 0xB1u, m.width), 2u, m.idx_reg, m.src0_reg, m.width);
    if (m.dst_reg != BUSTER_WF_EMIT_NONE)
    {
        wf_ke_move(e, m.dst_reg, BUSTER_WF_EMIT_RAX, 8u);
    }
}

// ---------------------------------------------------------------------------
// Arithmetic
// ---------------------------------------------------------------------------

static void wf_ke_divide(WfEmit* e, WfOptPhysMop m)
{
    const bool is_signed = m.op == WF_MOP2_IDIV || m.op == WF_MOP2_IREM;
    uint8_t op = is_signed ? WF_MACH_IDIV : WF_MACH_DIV;
    if (m.cc_scale == BUSTER_WF_B2_HIGH_PRODUCT)
    {
        op = is_signed ? WF_MACH_IMUL1 : WF_MACH_MUL;
    }
    else if (m.width < 4)
    {
        wf_ke_refuse(e, "a division narrower than 32 bits");
    }
    else if (is_signed)
    {
        wf_ke_rr(e, WF_MACH_CQO, m.width, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    }
    else
    {
        wf_ke_rr(e, WF_MACH_XOR_ZERO, 4u, BUSTER_WF_B2_GPR_RDX, BUSTER_WF_B2_GPR_RDX, BUSTER_WF_EMIT_NONE);
    }
    wf_ke_rr(e, op, m.width, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE, m.src1_reg);
}

// Baseline rol/ror by immediate (C0/C1 /0 or /1 ib) or by %cl (D2/D3 /0 or /1), widths 1, 2, 4, 8.
static void wf_ke_rotate_raw(WfEmit* e, bool left, bool by_imm, uint8_t width, uint8_t dst, uint8_t imm)
{
    uint64_t bytes = 0u;
    uint8_t n = 0u;
    if (width == 2u)
    {
        bytes |= UINT64_C(0x66);
        n += 1u;
    }
    if (width == 8u || dst >= 8u || (width == 1u && dst >= 4u))
    {
        const uint64_t rex = 0x40u | (width == 8u ? 8u : 0u) | (uint32_t)(dst >> 3);
        bytes |= rex << (8u * n);
        n += 1u;
    }
    const uint64_t opc = width == 1u ? (by_imm ? 0xC0u : 0xD2u) : (by_imm ? 0xC1u : 0xD3u);
    const uint64_t modrm = (left ? 0xC0u : 0xC8u) | (uint32_t)(dst & 7u);
    bytes |= opc << (8u * n);
    n += 1u;
    bytes |= modrm << (8u * n);
    n += 1u;
    if (by_imm)
    {
        bytes |= (uint64_t)imm << (8u * n);
        n += 1u;
    }
    e->raw_regs |= (UINT32_C(1) << dst) | (by_imm ? 0u : (UINT32_C(1) << BUSTER_WF_B2_GPR_RCX));
    wf_ke_raw(e, bytes, n);
}

// BMI2 rorx $imm8, src, dst (VEX.LZ.F2.0F3A.W0/W1 F0 /r ib), widths 4 and 8.
static void wf_ke_rorx_raw(WfEmit* e, uint8_t width, uint8_t dst, uint8_t src, uint8_t imm)
{
    const uint64_t b1 = (dst < 8u ? 0x80u : 0u) | 0x40u | (src < 8u ? 0x20u : 0u) | 0x03u;
    const uint64_t b2 = (width == 8u ? 0x80u : 0u) | 0x7Bu;
    const uint64_t modrm = 0xC0u | ((uint32_t)(dst & 7u) << 3) | (uint32_t)(src & 7u);
    e->raw_regs |= (UINT32_C(1) << dst) | (UINT32_C(1) << src);
    wf_ke_raw(e, 0xC4u | (b1 << 8) | (b2 << 16) | (UINT64_C(0xF0) << 24) | (modrm << 32) | ((uint64_t)imm << 40), 6u);
}

// A rotate by immediate (rol/ror or BMI2 rorx) or by register (rol/ror %cl).
static void wf_ke_rotate(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t rot = m.cc_scale & 0x3Fu;
    const bool left = m.op == WF_MOP2_SHLX;
    const bool by_imm = (m.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
    const uint8_t w = m.width;
    const uint8_t dst = m.dst_reg;
    if ((m.op != WF_MOP2_SHLX && m.op != WF_MOP2_SHRX) || (w != 1u && w != 2u && w != 4u && w != 8u))
    {
        wf_ke_refuse(e, "a rotate of an unsupported form or width");
    }
    else if (rot == BUSTER_WF_B2_ROT_RORX)
    {
        if (left || !by_imm || (w != 4u && w != 8u) || (e->isa & BUSTER_WF_B2_ISA_BMI2) == 0u)
        {
            wf_ke_refuse(e, "rorx without BMI2 or with an unsupported operand");
        }
        else
        {
            wf_ke_rorx_raw(e, w, dst, m.src0_reg, (uint8_t)m.disp);
        }
    }
    else if (rot != BUSTER_WF_B2_ROT_TW || dst != m.src0_reg)
    {
        wf_ke_refuse(e, "a two-address rotate whose result is not its operand");
    }
    else if (by_imm)
    {
        wf_ke_rotate_raw(e, left, true, w, dst, (uint8_t)m.disp);
    }
    else
    {
        const uint8_t rcx = BUSTER_WF_B2_GPR_RCX;
        const uint8_t count = m.src1_reg;
        if (count == rcx)
        {
            wf_ke_rotate_raw(e, left, false, w, dst, 0u);
        }
        else if (dst == count)
        {
            wf_ke_swap(e, rcx, dst, 8u);
            wf_ke_rotate_raw(e, left, false, w, rcx, 0u);
            wf_ke_swap(e, rcx, dst, 8u);
        }
        else
        {
            const uint8_t at = dst == rcx ? count : dst;
            wf_ke_swap(e, rcx, count, 8u);
            wf_ke_rotate_raw(e, left, false, w, at, 0u);
            wf_ke_swap(e, rcx, count, 8u);
        }
    }
}

// A shift by a register (or a rotate, when cc_scale is nonzero). Without BMI2 the count must be in cl, so it trades
// places with rcx around the shift.
static void wf_ke_shift(WfEmit* e, WfOptPhysMop m)
{
    if ((m.cc_scale & 0x3Fu) != 0u)
    {
        wf_ke_rotate(e, m);
    }
    else
    {
        const uint8_t by_cl = m.op == WF_MOP2_SHLX ? WF_MACH_SHL_CL : m.op == WF_MOP2_SHRX ? WF_MACH_SHR_CL : WF_MACH_SAR_CL;
        const uint8_t rcx = BUSTER_WF_B2_GPR_RCX;
        const uint8_t count = m.src1_reg;
        const uint8_t dst = m.dst_reg;
        if (m.width < 4u)
        {
            wf_ke_refuse(e, "a shift narrower than 32 bits");
        }
        else if ((e->isa & BUSTER_WF_B2_ISA_BMI2) != 0u)
        {
            wf_ke_push(e, m);
        }
        else if (count == dst)
        {
            wf_ke_refuse(e, "a shift's result is in its count's register");
        }
        else
        {
            // The value goes into the result's register, whose contents are in the count's while that and rcx trade places.
            wf_ke_move(e, dst, m.src0_reg, m.width);
            const uint8_t at = count != rcx && dst == rcx ? count : dst;
            if (count != rcx)
            {
                wf_ke_swap(e, rcx, count, 8u);
            }
            wf_ke_rr(e, by_cl, m.width, at, at, rcx);
            if (count != rcx)
            {
                wf_ke_swap(e, rcx, count, 8u);
            }
        }
    }
}

static void wf_ke_setcc(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t cc = wf_b2_unpack_cc(m.cc_scale);
    if (cc == BUSTER_WF_B2_CC_OEQ || cc == BUSTER_WF_B2_CC_UNE)
    {
        // The parity's answer, unless the operands differ.
        const uint32_t done = wf_ke_new_label(e);
        m.cc_scale = cc == BUSTER_WF_B2_CC_OEQ ? BUSTER_WF_EMIT_CC_NP : BUSTER_WF_EMIT_CC_P;
        wf_ke_push(e, m);
        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_E, done);
        wf_ke_const(e, m.dst_reg, cc == BUSTER_WF_B2_CC_UNE ? 1u : 0u, 4u);
        wf_ke_place(e, done);
    }
    else
    {
        wf_ke_push(e, m);
    }
}

// A choice between vector or mask registers, which have no conditional move.
static void wf_ke_cmov(WfEmit* e, WfOptPhysMop m)
{
    if (m.dst_reg >= BUSTER_WF_B2_XMM_BASE)
    {
        const uint32_t done = wf_ke_new_label(e);
        wf_ke_jcc(e, wf_b2_unpack_cc(m.cc_scale) ^ 1u, done);
        if ((m.flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u)
        {
            const WfEmitAt slot = wf_ke_slot(e, m.disp);
            wf_ke_load(e, m.width, m.dst_reg, slot.base, slot.disp);
        }
        else
        {
            wf_ke_move(e, m.dst_reg, m.src1_reg, m.width > 16u || wf_ke_is_mask(m.dst_reg) ? m.width : 16u);
        }
        wf_ke_place(e, done);
    }
    else
    {
        m.disp = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u ? m.disp - e->bias : m.disp;
        wf_ke_push(e, m);
    }
}

static void wf_ke_fneg(WfEmit* e, WfOptPhysMop m)
{
    const uint64_t sign = m.width == 4u ? UINT64_C(0x80000000) : UINT64_C(0x8000000000000000);
    if (m.width != 4u && m.width != 8u)
    {
        wf_ke_refuse(e, "a negation of an unknown width");
    }
    wf_ke_move(e, m.dst_reg, m.src0_reg, 16u);
    WfOptPhysMop x = wf_ke_mop(WF_MACH_XORPS, 16u, m.dst_reg, m.dst_reg, BUSTER_WF_EMIT_NONE);
    x.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
    x.disp = wf_ke_pool(e, sign, 0u);
    x.imm32 = (int32_t)BUSTER_WF_EMIT_SYM_CONSTS;
    wf_ke_push(e, x);
}

static void wf_ke_alloca(WfEmit* e, WfOptPhysMop m)
{
    // The new block lies above the outgoing arguments, which stay at rsp.
    wf_ke_move(e, m.dst_reg, m.src0_reg, 8u);
    wf_ke_ri(e, WF_MOP2_ADD_RI, 8u, m.dst_reg, 15);
    wf_ke_ri(e, WF_MOP2_AND_RI, 8u, m.dst_reg, -16);
    wf_ke_rr(e, WF_MOP2_SUB_RR, 8u, BUSTER_WF_EMIT_RSP, BUSTER_WF_EMIT_RSP, m.dst_reg);
    wf_ke_align_stack(e);
    wf_ke_lea(e, m.dst_reg, BUSTER_WF_EMIT_RSP, (int32_t)e->outgoing);
}

// ---------------------------------------------------------------------------
// long double and __int128
// ---------------------------------------------------------------------------

// The x87 operation OPCODE /EXTENSION on memory at [rbp + DISP].
static void wf_ke_x87(WfEmit* e, uint32_t opcode, uint32_t extension, int32_t disp)
{
    wf_ke_raw(e, (uint64_t)opcode | ((uint64_t)(0x85u | (extension << 3)) << 8) | ((uint64_t)(uint32_t)disp << 16), 6u);
}

#define BUSTER_WF_EMIT_FLD_M32 0xD9u, 0u
#define BUSTER_WF_EMIT_FLD_M64 0xDDu, 0u
#define BUSTER_WF_EMIT_FSTP_M32 0xD9u, 3u
#define BUSTER_WF_EMIT_FSTP_M64 0xDDu, 3u
#define BUSTER_WF_EMIT_FILD_M64 0xDFu, 5u
#define BUSTER_WF_EMIT_FISTP_M64 0xDFu, 7u
#define BUSTER_WF_EMIT_FNSTCW 0xD9u, 7u
#define BUSTER_WF_EMIT_FLDCW 0xD9u, 5u

// A value in a vector register onto the x87 stack, through the frame, whatever its width.
static void wf_ke_x87_push(WfEmit* e, uint8_t reg, uint8_t ty, int32_t at)
{
    wf_ke_store(e, wf_b2_type_width(ty), reg, BUSTER_WF_EMIT_RBP, at);
    if (ty == WF_IR_TY_F32)
    {
        wf_ke_x87(e, BUSTER_WF_EMIT_FLD_M32, at);
    }
    else if (ty == WF_IR_TY_F64)
    {
        wf_ke_x87(e, BUSTER_WF_EMIT_FLD_M64, at);
    }
    else
    {
        wf_ke_x87(e, BUSTER_WF_EMIT_FLD_M80, at);
    }
}

static void wf_ke_x87_pop(WfEmit* e, uint8_t reg, uint8_t ty, int32_t at)
{
    if (ty == WF_IR_TY_F32)
    {
        wf_ke_x87(e, BUSTER_WF_EMIT_FSTP_M32, at);
    }
    else if (ty == WF_IR_TY_F64)
    {
        wf_ke_x87(e, BUSTER_WF_EMIT_FSTP_M64, at);
    }
    else
    {
        wf_ke_x87(e, BUSTER_WF_EMIT_FSTP_M80, at);
    }
    wf_ke_load(e, wf_b2_type_width(ty), reg, BUSTER_WF_EMIT_RBP, at);
}

// An operation with a long double operand or result. The operands are in vector registers, and B2 treats it as a call.
static void wf_ke_wide_fp(WfEmit* e, WfOptPhysMop m, uint8_t op, uint8_t pred, uint8_t from, uint8_t to)
{
    const int32_t a = -(int32_t)e->scratch;
    const int32_t b = a + 16;
    const uint8_t rax = BUSTER_WF_EMIT_RAX;
    switch (op)
    {
        case WF_IR_OP_FADD:
        case WF_IR_OP_FSUB:
        case WF_IR_OP_FMUL:
        case WF_IR_OP_FDIV:
        {
            // faddp, fsubp, fmulp and fdivp st(1), st.
            const uint32_t second = op == WF_IR_OP_FADD ? 0xC1u : op == WF_IR_OP_FMUL ? 0xC9u : op == WF_IR_OP_FSUB ? 0xE9u : 0xF9u;
            wf_ke_x87_push(e, m.src0_reg, from, a);
            wf_ke_x87_push(e, m.src1_reg, from, b);
            wf_ke_raw(e, 0xDEu | (second << 8), 2u);
            wf_ke_x87_pop(e, m.dst_reg, to, a);
            break;
        }
        case WF_IR_OP_FNEG:
            wf_ke_x87_push(e, m.src0_reg, from, a);
            wf_ke_raw(e, 0xE0D9u, 2u); // fchs
            wf_ke_x87_pop(e, m.dst_reg, to, a);
            break;
        case WF_IR_OP_FPEXT:
        case WF_IR_OP_FPTRUNC:
        case WF_IR_OP_BITCAST:
            wf_ke_x87_push(e, m.src0_reg, from, a);
            wf_ke_x87_pop(e, m.dst_reg, to, a);
            break;
        case WF_IR_OP_FCMP:
        {
            bool swap = false;
            const uint8_t cc = wf_b2_fcmp_to_x86_cc(pred, &swap);
            wf_ke_x87_push(e, swap ? m.src0_reg : m.src1_reg, from, a);
            wf_ke_x87_push(e, swap ? m.src1_reg : m.src0_reg, from, b);
            wf_ke_raw(e, (pred & BUSTER_WF_IR_FCMP_SIGNAL) != 0u ? 0xD8DDF1DFu : 0xD8DDE9DFu, 4u); // (u)fcomip st, st(1); fstp st(0)
            WfOptPhysMop set = wf_ke_mop(WF_MOP2_SETCC, 1u, m.dst_reg, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
            set.cc_scale = cc;
            wf_ke_setcc(e, set);
            break;
        }
        case WF_IR_OP_SITOFP:
        {
            WfOptPhysMop wide = wf_ke_mop(WF_MOP2_SEXT_RR, 8u, rax, m.src0_reg, BUSTER_WF_EMIT_NONE);
            wide.cc_scale = 4u;
            if (wf_b2_type_width(from) == 4u)
            {
                wf_ke_push(e, wide);
            }
            else
            {
                wf_ke_move(e, rax, m.src0_reg, 8u);
            }
            wf_ke_store(e, 8u, rax, BUSTER_WF_EMIT_RBP, a);
            wf_ke_x87(e, BUSTER_WF_EMIT_FILD_M64, a);
            wf_ke_x87_pop(e, m.dst_reg, to, a);
            break;
        }
        case WF_IR_OP_FPTOSI:
            // fistp rounds as the control word says; C truncates.
            wf_ke_x87_push(e, m.src0_reg, from, a);
            wf_ke_x87(e, BUSTER_WF_EMIT_FNSTCW, b);
            wf_ke_load(e, 2u, rax, BUSTER_WF_EMIT_RBP, b);
            wf_ke_ri(e, WF_MOP2_OR_RI, 4u, rax, 0xC00);
            wf_ke_store(e, 2u, rax, BUSTER_WF_EMIT_RBP, b + 2);
            wf_ke_x87(e, BUSTER_WF_EMIT_FLDCW, b + 2);
            wf_ke_x87(e, BUSTER_WF_EMIT_FISTP_M64, a);
            wf_ke_x87(e, BUSTER_WF_EMIT_FLDCW, b);
            wf_ke_load(e, wf_b2_type_width(to), m.dst_reg, BUSTER_WF_EMIT_RBP, a);
            break;
        default:
            wf_ke_refuse(e, "a long double operation the scalar path doesn't expand");
            break;
    }
}

// An __int128's halves, from a vector register to LO and HI, and back.
static void wf_ke_split(WfEmit* e, uint8_t reg, uint8_t lo, uint8_t hi, int32_t at)
{
    wf_ke_store(e, 16u, reg, BUSTER_WF_EMIT_RBP, at);
    wf_ke_load(e, 8u, lo, BUSTER_WF_EMIT_RBP, at);
    wf_ke_load(e, 8u, hi, BUSTER_WF_EMIT_RBP, at + 8);
}

static void wf_ke_join(WfEmit* e, uint8_t reg, uint8_t lo, uint8_t hi, int32_t at)
{
    wf_ke_store(e, 8u, lo, BUSTER_WF_EMIT_RBP, at);
    wf_ke_store(e, 8u, hi, BUSTER_WF_EMIT_RBP, at + 8);
    wf_ke_load(e, 16u, reg, BUSTER_WF_EMIT_RBP, at);
}

// The pair HI:LO shifted by cl, TMP free. A count of 64 or more moves one half into the other.
static void wf_ke_shift_pair(WfEmit* e, uint8_t op, uint8_t lo, uint8_t hi, uint8_t tmp)
{
    const uint8_t rcx = BUSTER_WF_B2_GPR_RCX;
    const bool left = op == WF_IR_OP_SHL;
    const uint8_t to = left ? hi : lo;   // the half that takes bits from the other
    const uint8_t from = left ? lo : hi;
    const uint8_t fill = op == WF_IR_OP_SHL ? WF_MACH_SHL_CL : op == WF_IR_OP_LSHR ? WF_MACH_SHR_CL : WF_MACH_SAR_CL;
    const uint32_t big = wf_ke_new_label(e);
    const uint32_t done = wf_ke_new_label(e);
    wf_ke_cmp_imm(e, 4u, rcx, 64);
    wf_ke_jcc(e, BUSTER_WF_EMIT_CC_AE, big);
    // from's bits that cross go through tmp in two shifts, 1 and 63 - count, so that a count of 0 moves none.
    wf_ke_move(e, tmp, from, 8u);
    wf_ke_rr(e, left ? WF_MACH_SHL_CL : WF_MACH_SHR_CL, 8u, to, to, rcx);
    wf_ke_rr(e, fill, 8u, from, from, rcx);
    wf_ke_ri(e, left ? WF_MOP2_SHR_RI : WF_MOP2_SHL_RI, 8u, tmp, 1);
    wf_ke_ri(e, WF_MOP2_XOR_RI, 4u, rcx, 63);
    wf_ke_rr(e, left ? WF_MACH_SHR_CL : WF_MACH_SHL_CL, 8u, tmp, tmp, rcx);
    wf_ke_rr(e, WF_MOP2_OR_RR, 8u, to, to, tmp);
    wf_ke_jmp(e, done);
    wf_ke_place(e, big);
    wf_ke_move(e, to, from, 8u);
    wf_ke_rr(e, fill, 8u, to, to, rcx); // the processor takes the count modulo 64
    if (op == WF_IR_OP_ASHR)
    {
        wf_ke_ri(e, WF_MOP2_SAR_RI, 8u, from, 63);
    }
    else
    {
        wf_ke_const(e, from, 0u, 8u);
    }
    wf_ke_place(e, done);
}

// Calls HELPER of the compiler's runtime with an __int128 or two in general registers, already in place.
static void wf_ke_wide_int(WfEmit* e, WfOptPhysMop m, uint8_t op, uint8_t pred, uint8_t from, uint8_t to)
{
    const int32_t at = -(int32_t)e->scratch;
    const uint8_t lo = BUSTER_WF_EMIT_RAX;
    const uint8_t hi = BUSTER_WF_B2_GPR_RDX;
    const uint8_t lo2 = BUSTER_WF_B2_GPR_RCX;
    const uint8_t hi2 = BUSTER_WF_B2_GPR_R8;
    const uint8_t t0 = BUSTER_WF_B2_GPR_R9;
    const uint8_t t1 = BUSTER_WF_B2_GPR_R10;
    const uint8_t none = BUSTER_WF_EMIT_NONE;
    const bool divides = op >= WF_IR_OP_SDIV && op <= WF_IR_OP_UREM;
    const bool two = m.src1_reg != none;
    bool joins = to == WF_IR_TY_I128;
    if (divides)
    {
        wf_ke_split(e, m.src0_reg, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, at);
        wf_ke_split(e, m.src1_reg, BUSTER_WF_B2_GPR_RDX, BUSTER_WF_B2_GPR_RCX, at);
        wf_ke_call(e, BUSTER_WF_EMIT_SYM_HELPER + WF_EMIT_FN_DIVTI3 + (uint32_t)(op - WF_IR_OP_SDIV));
    }
    else if (from == WF_IR_TY_I128)
    {
        wf_ke_split(e, m.src0_reg, lo, hi, at);
        if (two)
        {
            wf_ke_split(e, m.src1_reg, lo2, hi2, at);
        }
    }
    switch (divides ? WF_IR_OP_COUNT : op)
    {
        case WF_IR_OP_COUNT:
            break;
        case WF_IR_OP_ADD:
            wf_ke_rr(e, WF_MOP2_ADD_RR, 8u, lo, lo, lo2);
            wf_ke_rr(e, WF_MACH_ADC_RR, 8u, hi, hi, hi2);
            break;
        case WF_IR_OP_SUB:
            wf_ke_rr(e, WF_MOP2_SUB_RR, 8u, lo, lo, lo2);
            wf_ke_rr(e, WF_MACH_SBB_RR, 8u, hi, hi, hi2);
            break;
        case WF_IR_OP_AND:
        case WF_IR_OP_OR:
        case WF_IR_OP_XOR:
        {
            const uint8_t mop = op == WF_IR_OP_AND ? WF_MOP2_AND_RR : op == WF_IR_OP_OR ? WF_MOP2_OR_RR : WF_MOP2_XOR_RR;
            wf_ke_rr(e, mop, 8u, lo, lo, lo2);
            wf_ke_rr(e, mop, 8u, hi, hi, hi2);
            break;
        }
        case WF_IR_OP_MUL:
            // hi * lo2 + lo * hi2, over the 128-bit lo * lo2.
            wf_ke_rr(e, WF_MOP2_MUL_RR, 8u, hi2, hi2, lo);
            wf_ke_move(e, t0, hi, 8u);
            wf_ke_rr(e, WF_MOP2_MUL_RR, 8u, t0, t0, lo2);
            wf_ke_rr(e, WF_MACH_MUL, 8u, none, none, lo2);
            wf_ke_rr(e, WF_MOP2_ADD_RR, 8u, hi, hi, hi2);
            wf_ke_rr(e, WF_MOP2_ADD_RR, 8u, hi, hi, t0);
            break;
        case WF_IR_OP_NEG:
            wf_ke_rr(e, WF_MOP2_NEG, 8u, lo, lo, none);
            wf_ke_ri(e, WF_MACH_ADC_RI, 8u, hi, 0);
            wf_ke_rr(e, WF_MOP2_NEG, 8u, hi, hi, none);
            break;
        case WF_IR_OP_NOT:
            wf_ke_rr(e, WF_MOP2_NOT, 8u, lo, lo, none);
            wf_ke_rr(e, WF_MOP2_NOT, 8u, hi, hi, none);
            break;
        case WF_IR_OP_SHL:
        case WF_IR_OP_LSHR:
        case WF_IR_OP_ASHR:
            wf_ke_shift_pair(e, op, lo, hi, t1);
            break;
        case WF_IR_OP_ICMP:
        {
            const bool equality = pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE;
            // Greater and not greater are less and not less with the operands the other way round.
            const bool swap = pred == WF_IR_ICMP_SGT || pred == WF_IR_ICMP_SLE || pred == WF_IR_ICMP_UGT || pred == WF_IR_ICMP_ULE;
            const uint8_t cc = equality ? wf_b2_icmp_to_x86_cc(pred) : wf_b2_icmp_to_x86_cc(swap ? wf_b2_icmp_swap(pred) : pred);
            if (equality)
            {
                wf_ke_rr(e, WF_MOP2_XOR_RR, 8u, lo, lo, lo2);
                wf_ke_rr(e, WF_MOP2_XOR_RR, 8u, hi, hi, hi2);
                wf_ke_rr(e, WF_MOP2_OR_RR, 8u, lo, lo, hi);
            }
            else
            {
                wf_ke_rr(e, WF_MOP2_CMP_RR, 8u, none, swap ? lo2 : lo, swap ? lo : lo2);
                wf_ke_rr(e, WF_MACH_SBB_RR, 8u, swap ? hi2 : hi, swap ? hi2 : hi, swap ? hi : hi2);
            }
            WfOptPhysMop set = wf_ke_mop(WF_MOP2_SETCC, 1u, m.dst_reg, none, none);
            set.cc_scale = cc;
            wf_ke_push(e, set);
            joins = false;
            break;
        }
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_SEXT:
        {
            const uint8_t w = wf_b2_type_width(from);
            const bool is_signed = op == WF_IR_OP_SEXT;
            WfOptPhysMop x = wf_ke_mop(is_signed ? WF_MOP2_SEXT_RR : WF_MOP2_ZEXT_RR, 8u, lo, m.src0_reg, none);
            x.cc_scale = w;
            if (w == 8u)
            {
                wf_ke_move(e, lo, m.src0_reg, 8u);
            }
            else
            {
                wf_ke_push(e, x);
            }
            wf_ke_move(e, hi, lo, 8u);
            if (is_signed)
            {
                wf_ke_ri(e, WF_MOP2_SAR_RI, 8u, hi, 63);
            }
            else
            {
                wf_ke_const(e, hi, 0u, 8u);
            }
            break;
        }
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_PTRTOINT:
            wf_ke_move(e, m.dst_reg, lo, 8u);
            break;
        case WF_IR_OP_SITOFP:
        case WF_IR_OP_UITOFP:
        {
            const uint32_t k = to == WF_IR_TY_F32 ? 0u : to == WF_IR_TY_F64 ? 1u : 2u;
            wf_ke_move(e, BUSTER_WF_B2_GPR_RDI, lo, 8u);
            wf_ke_move(e, BUSTER_WF_B2_GPR_RSI, hi, 8u);
            wf_ke_call(e, BUSTER_WF_EMIT_SYM_HELPER + (op == WF_IR_OP_SITOFP ? WF_EMIT_FN_FLOATTISF : WF_EMIT_FN_FLOATUNTISF) + k);
            if (to == WF_IR_TY_F80)
            {
                wf_ke_x87_pop(e, m.dst_reg, to, at);
            }
            else
            {
                wf_ke_move(e, m.dst_reg, BUSTER_WF_B2_XMM_BASE, 16u);
            }
            break;
        }
        case WF_IR_OP_FPTOSI:
        case WF_IR_OP_FPTOUI:
        {
            const uint32_t k = from == WF_IR_TY_F32 ? 0u : from == WF_IR_TY_F64 ? 1u : 2u;
            if (from == WF_IR_TY_F80)
            {
                wf_ke_store(e, 16u, m.src0_reg, BUSTER_WF_EMIT_RSP, 0); // an argument in memory
            }
            else
            {
                wf_ke_move(e, BUSTER_WF_B2_XMM_BASE, m.src0_reg, 16u);
            }
            wf_ke_call(e, BUSTER_WF_EMIT_SYM_HELPER + (op == WF_IR_OP_FPTOSI ? WF_EMIT_FN_FIXSFTI : WF_EMIT_FN_FIXUNSSFTI) + k);
            break;
        }
        default:
            wf_ke_refuse(e, "an __int128 operation the scalar path doesn't expand");
            break;
    }
    if (joins)
    {
        wf_ke_join(e, m.dst_reg, lo, hi, at);
    }
}

static void wf_ke_wide(WfEmit* e, WfOptPhysMop m)
{
    const uint32_t what = (uint32_t)m.imm32;
    const uint8_t op = (uint8_t)what;
    const uint8_t pred = (uint8_t)(what >> 8);
    const uint8_t from = (uint8_t)(what >> 16);
    const uint8_t to = (uint8_t)(what >> 24);
    if (from == WF_IR_TY_I128 || to == WF_IR_TY_I128)
    {
        wf_ke_wide_int(e, m, op, pred, from, to);
    }
    else
    {
        wf_ke_wide_fp(e, m, op, pred, from, to);
    }
}

// ---------------------------------------------------------------------------
// Variable arguments
// ---------------------------------------------------------------------------

// The fields of System V's va_list.
#define BUSTER_WF_EMIT_VA_GP 0
#define BUSTER_WF_EMIT_VA_FP 4
#define BUSTER_WF_EMIT_VA_OVERFLOW 8
#define BUSTER_WF_EMIT_VA_SAVE 16

static void wf_ke_va_start(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t rax = BUSTER_WF_EMIT_RAX;
    const uint8_t ap = m.src0_reg == rax ? (uint8_t)BUSTER_WF_B2_GPR_R11 : m.src0_reg;
    wf_ke_move(e, ap, m.src0_reg, 8u);
    wf_ke_store_imm(e, 4u, (int32_t)(8u * e->places.gprs), ap, BUSTER_WF_EMIT_VA_GP);
    wf_ke_store_imm(e, 4u, (int32_t)(48u + 16u * e->places.xmms), ap, BUSTER_WF_EMIT_VA_FP);
    wf_ke_lea(e, rax, BUSTER_WF_EMIT_RBP, e->places.end);
    wf_ke_store(e, 8u, rax, ap, BUSTER_WF_EMIT_VA_OVERFLOW);
    wf_ke_lea(e, rax, BUSTER_WF_EMIT_RBP, -(int32_t)e->save);
    wf_ke_store(e, 8u, rax, ap, BUSTER_WF_EMIT_VA_SAVE);
}

static void wf_ke_va_copy(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t rax = BUSTER_WF_EMIT_RAX;
    WfEmitCopies c;
    wf_ke_copies_init(&c);
    c.from[BUSTER_WF_B2_GPR_RDI] = m.src0_reg;
    c.from[BUSTER_WF_B2_GPR_RSI] = m.src1_reg;
    wf_ke_copies(e, &c);
    for (int32_t at = 0; at < 24; at += 8)
    {
        wf_ke_load(e, 8u, rax, BUSTER_WF_B2_GPR_RSI, at);
        wf_ke_store(e, 8u, rax, BUSTER_WF_B2_GPR_RDI, at);
    }
}

// [BASE + DISP] += IMM, 4 bytes wide.
static void wf_ke_bump(WfEmit* e, uint8_t base, int32_t disp, int32_t imm)
{
    WfOptPhysMop m = wf_ke_mop(WF_MOP2_RMW_ADD, 4u, BUSTER_WF_EMIT_NONE, base, BUSTER_WF_EMIT_NONE);
    m.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_HAS_IMM;
    m.disp = disp;
    m.imm32 = imm;
    wf_ke_push(e, m);
}

// The next argument, whose address ends up in rcx: in the save area when the registers it wants had not run out, else in
// the overflow area. An aggregate in registers whose parts are not beside each other there is put together in its copy.
static void wf_ke_va_arg(WfEmit* e, WfOptPhysMop m)
{
    const uint8_t ap = BUSTER_WF_B2_GPR_RSI;
    const uint8_t at = BUSTER_WF_B2_GPR_RCX;
    const uint8_t gp = BUSTER_WF_EMIT_RAX;
    const uint8_t fp = BUSTER_WF_B2_GPR_RDX;
    const uint8_t tmp = BUSTER_WF_B2_GPR_RDI;
    const bool agg = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    const bool xmm = m.dst_reg >= BUSTER_WF_B2_XMM_BASE && m.dst_reg != BUSTER_WF_EMIT_NONE;
    const uint8_t cls = m.cc_scale != 0u ? m.cc_scale : (uint8_t)(xmm ? WF_IR_ABI_SSE : WF_IR_ABI_INT);
    const uint32_t size = agg ? (uint32_t)m.imm32 : m.width;
    const int32_t copy = agg ? m.disp - e->bias : 0;
    uint32_t gprs = 0u;
    uint32_t xmms = 0u;
    const bool in_regs = wf_ir_abi_takes_regs(cls, &gprs, &xmms);
    const uint32_t stack = wf_ke_new_label(e);
    const uint32_t done = wf_ke_new_label(e);
    wf_ke_move(e, ap, m.src0_reg, 8u);
    if (in_regs)
    {
        if (gprs != 0u)
        {
            wf_ke_load(e, 4u, gp, ap, BUSTER_WF_EMIT_VA_GP);
            wf_ke_cmp_imm(e, 4u, gp, (int32_t)(48u - 8u * gprs));
            wf_ke_jcc(e, BUSTER_WF_EMIT_CC_A, stack);
        }
        if (xmms != 0u)
        {
            wf_ke_load(e, 4u, fp, ap, BUSTER_WF_EMIT_VA_FP);
            wf_ke_cmp_imm(e, 4u, fp, (int32_t)(176u - 16u * xmms));
            wf_ke_jcc(e, BUSTER_WF_EMIT_CC_A, stack);
        }
        wf_ke_load(e, 8u, at, ap, BUSTER_WF_EMIT_VA_SAVE);
        if (gprs != 0u)
        {
            wf_ke_rr(e, WF_MOP2_ADD_RR, 8u, gp, gp, at);
            wf_ke_bump(e, ap, BUSTER_WF_EMIT_VA_GP, (int32_t)(8u * gprs));
        }
        if (xmms != 0u)
        {
            wf_ke_rr(e, WF_MOP2_ADD_RR, 8u, fp, fp, at);
            wf_ke_bump(e, ap, BUSTER_WF_EMIT_VA_FP, (int32_t)(16u * xmms));
        }
        const uint32_t base = wf_ir_abi_base(cls);
        if (base == WF_IR_ABI_INT || base == WF_IR_ABI_INT_INT)
        {
            wf_ke_move(e, at, gp, 8u);
        }
        else if (base == WF_IR_ABI_SSE || base == WF_IR_ABI_VEC16)
        {
            wf_ke_move(e, at, fp, 8u);
        }
        else
        {
            int32_t g = 0;
            int32_t x = 0;
            for (uint32_t part = 0u; part < 2u; part += 1u)
            {
                const uint8_t kind = wf_ir_abi_part(cls, part);
                if (kind != 0u)
                {
                    wf_ke_load(e, 8u, tmp, kind == 1u ? gp : fp, kind == 1u ? g : x);
                    wf_ke_store(e, 8u, tmp, BUSTER_WF_EMIT_RBP, copy + 8 * (int32_t)part);
                    g += kind == 1u ? 8 : 0;
                    x += kind > 1u ? 16 : 0;
                }
            }
            wf_ke_lea(e, at, BUSTER_WF_EMIT_RBP, copy);
        }
        wf_ke_jmp(e, done);
    }
    wf_ke_place(e, stack);
    wf_ke_load(e, 8u, at, ap, BUSTER_WF_EMIT_VA_OVERFLOW);
    const int32_t align = !agg && m.width == 16u ? 16 : (int32_t)wf_ir_abi_align(cls);
    if (align > 8)
    {
        wf_ke_ri(e, WF_MOP2_ADD_RI, 8u, at, align - 1);
        wf_ke_ri(e, WF_MOP2_AND_RI, 8u, at, -align);
    }
    if (cls != WF_IR_ABI_EMPTY)
    {
        wf_ke_lea(e, tmp, at, (int32_t)((size + 7u) & ~7u));
        wf_ke_store(e, 8u, tmp, ap, BUSTER_WF_EMIT_VA_OVERFLOW);
    }
    wf_ke_place(e, done);
    if (m.dst_reg != BUSTER_WF_EMIT_NONE && agg)
    {
        wf_ke_move(e, m.dst_reg, at, 8u);
    }
    else if (m.dst_reg != BUSTER_WF_EMIT_NONE)
    {
        wf_ke_load(e, m.width, m.dst_reg, at, 0);
    }
}

// ---------------------------------------------------------------------------
// Switches
// ---------------------------------------------------------------------------

typedef struct WfEmitCase WfEmitCase;
struct WfEmitCase
{
    int64_t lo;
    int64_t hi;
    uint32_t label;
};

// Ascending ranges of one label each, from the block's sorted cases; the values are read as signed ones of the index's width.
static uint32_t wf_ke_ranges(WfEmit* e, const WfOptBlock* blk, uint8_t width, WfEmitCase* r)
{
    const uint32_t term = blk->inst_off + blk->inst_count - 1u;
    const uint32_t first = wf_ir_aux_lo(e->fn->aux[term].imm_u64);
    const uint32_t count = wf_ir_aux_hi(e->fn->aux[term].imm_u64);
    const uint32_t bits = 64u - 8u * width;
    uint32_t n = 0u;
    for (uint32_t c = 0u; c < count; c += 1u)
    {
        const int64_t value = (int64_t)((uint64_t)e->fn->switch_cases[first + c].value << bits) >> bits;
        r[c] = (WfEmitCase){ .lo = value, .hi = value, .label = wf_ke_edge_label(e, blk->succ_off + 1u + c) };
    }
    // An unsigned index's cases above the signed maximum come last in the IR and are the smallest here.
    uint32_t wrap = 1u;
    while (wrap < count && r[wrap - 1u].lo < r[wrap].lo)
    {
        wrap += 1u;
    }
    for (uint32_t c = 0u; c < count; c += 1u)
    {
        r[count + c] = r[wrap + c < count ? wrap + c : wrap + c - count];
    }
    for (uint32_t c = 0u; c < count; c += 1u)
    {
        const WfEmitCase next = r[count + c];
        if (n != 0u && next.lo <= r[n - 1u].hi)
        {
            wf_ke_refuse(e, "a switch's cases are not in order");
        }
        if (n != 0u && next.label == r[n - 1u].label && next.lo == r[n - 1u].hi + 1)
        {
            r[n - 1u].hi = next.hi;
        }
        else
        {
            r[n] = next;
            n += 1u;
        }
    }
    return n;
}

// The way to ranges [FIRST, LAST) for a value known to be in LOW..HIGH: a search that halves the ranges, down to one, which
// is compared only on the sides where the value could still miss it.
typedef struct WfEmitSearch WfEmitSearch;
struct WfEmitSearch
{
    int64_t low;
    int64_t high;
    uint32_t first;
    uint32_t last;
    uint32_t label; // where this part of the search starts, or UINT32_MAX straight on
};

static bool wf_ke_fits_i32(int64_t v)
{
    return v >= INT32_MIN && v <= INT32_MAX;
}

// A switch's index is in a register or, when K-RA had none free, in its spill slot; SPARE is a free register or none.
typedef struct WfEmitIndex WfEmitIndex;
struct WfEmitIndex
{
    uint8_t width;
    uint8_t reg;
    uint8_t spare;
    int32_t slot;
};

static void wf_ke_cmp_index(WfEmit* e, const WfEmitIndex* x, int64_t value)
{
    const bool memory = x->reg == BUSTER_WF_EMIT_NONE;
    if (!wf_ke_fits_i32(value) && x->spare == BUSTER_WF_EMIT_NONE)
    {
        wf_ke_refuse(e, "a switch case outside 32 bits with every register in use");
    }
    else
    {
        const bool wide = !wf_ke_fits_i32(value);
        WfOptPhysMop m = wf_ke_mop(wide ? WF_MOP2_CMP_RR : WF_MOP2_CMP_RI, x->width, BUSTER_WF_EMIT_NONE, memory ? BUSTER_WF_EMIT_RBP : x->reg,
                                   wide ? x->spare : BUSTER_WF_EMIT_NONE);
        if (wide)
        {
            wf_ke_const(e, x->spare, (uint64_t)value, 8u);
        }
        m.flags = (uint8_t)((wide ? 0u : BUSTER_WF_PMOP_F_HAS_IMM) | (memory ? BUSTER_WF_PMOP_F_HAS_MEM : 0u));
        m.disp = memory ? x->slot : wide ? 0 : (int32_t)value;
        m.imm32 = memory ? (int32_t)value : 0;
        wf_ke_push(e, m);
    }
}

static void wf_ke_search(WfEmit* e, const WfEmitCase* r, uint32_t n, const WfEmitIndex* x, uint32_t otherwise)
{
    const uint8_t width = x->width;
    WfEmitSearch todo[40];
    uint32_t top = 1u;
    todo[0] = (WfEmitSearch){
        .low = width == 8u ? INT64_MIN : INT32_MIN,
        .high = width == 8u ? INT64_MAX : INT32_MAX,
        .last = n,
        .label = UINT32_MAX,
    };
    while (top != 0u && e->refused == NULL)
    {
        top -= 1u;
        const WfEmitSearch s = todo[top];
        const uint32_t count = s.last - s.first;
        if (s.label != UINT32_MAX)
        {
            wf_ke_place(e, s.label);
        }
        if (count == 0u)
        {
            wf_ke_jmp(e, otherwise);
        }
        else if (count <= 3u)
        {
            // A few ranges one after another. Each miss below one is a miss of all, since they ascend.
            int64_t low = s.low;
            bool done = false;
            for (uint32_t k = s.first; k < s.last && !done; k += 1u)
            {
                const WfEmitCase c = r[k];
                if (c.lo == c.hi && (c.lo > low || c.hi < s.high))
                {
                    wf_ke_cmp_index(e, x, c.lo);
                    wf_ke_jcc(e, BUSTER_WF_EMIT_CC_E, c.label);
                }
                else
                {
                    if (c.lo > low)
                    {
                        wf_ke_cmp_index(e, x, c.lo);
                        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_L, otherwise);
                    }
                    if (c.hi < s.high)
                    {
                        wf_ke_cmp_index(e, x, c.hi);
                        wf_ke_jcc(e, BUSTER_WF_EMIT_CC_G ^ 1u, c.label);
                        low = c.hi + 1;
                    }
                    else
                    {
                        wf_ke_jmp(e, c.label);
                        done = true;
                    }
                }
            }
            if (!done && (top != 0u || otherwise != e->next_label))
            {
                wf_ke_jmp(e, otherwise);
            }
        }
        else
        {
            const uint32_t mid = s.first + count / 2u;
            const uint32_t below = wf_ke_new_label(e);
            wf_ke_cmp_index(e, x, r[mid].lo);
            wf_ke_jcc(e, BUSTER_WF_EMIT_CC_L, below);
            todo[top] = (WfEmitSearch){ .low = s.low, .high = r[mid].lo - 1, .first = s.first, .last = mid, .label = below };
            todo[top + 1u] = (WfEmitSearch){ .low = r[mid].lo, .high = s.high, .first = mid, .last = s.last, .label = UINT32_MAX };
            top += 2u;
        }
    }
}

// -O0's rule for a table (#5744, #5773): enough cases, dense enough, and not too long.
#define BUSTER_WF_EMIT_TABLE_CASES 48u
#define BUSTER_WF_EMIT_TABLE_SPARSE 10u
#define BUSTER_WF_EMIT_TABLE_MOST 4096u

static void wf_ke_table(WfEmit* e, const WfEmitCase* r, uint32_t n, uint8_t width, WfOptPhysMop m, uint32_t otherwise)
{
    WfOptEmitOut* const out = e->out;
    const uint8_t at = m.dst_reg;
    const uint8_t index = m.src1_reg;
    const int64_t lo = r[0].lo;
    const uint32_t span = (uint32_t)(r[n - 1u].hi - lo) + 1u;
    const uint32_t label = wf_ke_new_label(e);
    WfOptPhysMop sub = wf_ke_mop(WF_MOP2_LEA_SIB, width, index, m.src0_reg, BUSTER_WF_EMIT_NONE);
    sub.disp = (int32_t)-lo;
    wf_ke_push(e, sub);
    wf_ke_cmp_imm(e, width, index, (int32_t)(span - 1u));
    wf_ke_jcc(e, BUSTER_WF_EMIT_CC_A, otherwise);
    WfOptPhysMop lea = wf_ke_mop(WF_MACH_LEA_LABEL, 8u, at, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    lea.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
    lea.disp = (int32_t)label;
    wf_ke_push(e, lea);
    WfOptPhysMop load = wf_ke_mop(WF_MOP2_SEXT_RM, 8u, index, at, index);
    load.flags = BUSTER_WF_PMOP_F_HAS_MEM;
    load.cc_scale = wf_b2_pack_cc_scale(4u, 2u, false);
    wf_ke_push(e, load);
    wf_ke_rr(e, WF_MOP2_ADD_RR, 8u, index, index, at);
    wf_ke_rr(e, WF_MOP2_JMP_IND, 8u, BUSTER_WF_EMIT_NONE, index, BUSTER_WF_EMIT_NONE);
    wf_ke_place(e, label);
    out->tables[out->table_count] = (WfOptEmitTable){ .label = label, .entry_first = out->entry_count, .entry_count = span };
    out->table_count += 1u;
    uint32_t* const entry = out->entries + out->entry_count;
    for (uint32_t k = 0u; k < span; k += 1u)
    {
        entry[k] = otherwise;
        if ((k & 1u) == 0u)
        {
            wf_ke_raw(e, 0u, k + 1u < span ? 8u : 4u);
        }
    }
    for (uint32_t c = 0u; c < n; c += 1u)
    {
        for (int64_t v = r[c].lo; v <= r[c].hi; v += 1)
        {
            entry[v - lo] = r[c].label;
        }
    }
    out->entry_count += span;
}

static void wf_ke_switch(WfEmit* e, WfOptIrArena* arena, WfOptPhysMop m)
{
    const WfOptBlock* const blk = &e->fn->blocks[e->cur_bb];
    const uint32_t term = blk->inst_off + blk->inst_count - 1u;
    const uint32_t count = wf_ir_aux_hi(e->fn->aux[term].imm_u64);
    const uint8_t width = wf_b2_type_width(wf_ke_type(e->fn, e->fn->insts[term].op0));
    WfEmitCase* const r = (WfEmitCase*)wf_opt_ir_arena_alloc(arena, (size_t)(count + 1u) * 2u * sizeof(WfEmitCase), 64u);
    if (r == NULL)
    {
        wf_ke_refuse(e, "no memory for a switch");
    }
    else if (width != 4u && width != 8u)
    {
        wf_ke_refuse(e, "a switch on an index narrower than 32 bits");
    }
    else
    {
        const uint32_t otherwise = wf_ke_edge_label(e, blk->succ_off);
        const uint32_t n = count != 0u ? wf_ke_ranges(e, blk, width, r) : 0u;
        const bool in_i32 = n == 0u || (wf_ke_fits_i32(r[0].lo) && wf_ke_fits_i32(r[n - 1u].hi) && r[0].lo != INT32_MIN);
        uint64_t covered = 0u;
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            covered += (uint64_t)r[k].hi - (uint64_t)r[k].lo + 1u;
        }
        // From INT64_MIN to INT64_MAX this is 0. Such cases don't fit 32 bits, which is asked first.
        const uint64_t span = n != 0u ? (uint64_t)r[n - 1u].hi - (uint64_t)r[0].lo + 1u : 0u;
        const WfEmitIndex x = { .width = width, .reg = m.src0_reg, .spare = m.dst_reg, .slot = m.disp - e->bias };
        if (in_i32 && m.src0_reg != BUSTER_WF_EMIT_NONE && count >= BUSTER_WF_EMIT_TABLE_CASES && span <= BUSTER_WF_EMIT_TABLE_SPARSE * covered &&
                 span <= BUSTER_WF_EMIT_TABLE_MOST && m.dst_reg != BUSTER_WF_EMIT_NONE)
        {
            wf_ke_table(e, r, n, width, m, otherwise);
        }
        else
        {
            wf_ke_search(e, r, n, &x, otherwise);
        }
    }
}

// ---------------------------------------------------------------------------
// The stream
// ---------------------------------------------------------------------------

// Ops that are not one instruction as they stand, or not always. The low two bits count expansion units.
// STACK marks the ops whose operands can change the outgoing area or the register save area.
#define BUSTER_WF_EMIT_X 1u
#define BUSTER_WF_EMIT_MANY 3u
#define BUSTER_WF_EMIT_STACK 4u
_Static_assert(WF_MOP2_OP_COUNT == 128 && WF_MOP2_NOP == 0, "two byte tables and NOP in the masked lanes");
static const uint8_t wf_ke_special[128] __attribute__((aligned(64))) = {
    [WF_MOP2_NOP] = BUSTER_WF_EMIT_X,          [WF_MOP2_HOME_MOV] = BUSTER_WF_EMIT_X,
    [WF_MOP2_MOV_RI32] = BUSTER_WF_EMIT_X,
    [WF_MOP2_MOV_RI64] = BUSTER_WF_EMIT_X,     [WF_MOP2_MOV_FCONST] = BUSTER_WF_EMIT_X,
    [WF_MOP2_MOV_UNDEF] = BUSTER_WF_EMIT_X,    [WF_MOP2_XCHG_RR] = BUSTER_WF_EMIT_X,
    [WF_MOP2_ARG_MOV] = BUSTER_WF_EMIT_X,      [WF_MOP2_STK_ARG] = BUSTER_WF_EMIT_X | BUSTER_WF_EMIT_STACK,
    [WF_MOP2_PARAM_IN] = BUSTER_WF_EMIT_X,     [WF_MOP2_ALL_DYN] = BUSTER_WF_EMIT_X,
    [WF_MOP2_SHLX] = BUSTER_WF_EMIT_X,         [WF_MOP2_SHRX] = BUSTER_WF_EMIT_X,
    [WF_MOP2_SARX] = BUSTER_WF_EMIT_X,         [WF_MOP2_IDIV] = BUSTER_WF_EMIT_X,
    [WF_MOP2_UDIV] = BUSTER_WF_EMIT_X,         [WF_MOP2_IREM] = BUSTER_WF_EMIT_X,
    [WF_MOP2_UREM] = BUSTER_WF_EMIT_X,         [WF_MOP2_SETCC] = BUSTER_WF_EMIT_X,
    [WF_MOP2_CMOVCC] = BUSTER_WF_EMIT_X,       [WF_MOP2_SITOFP_RR] = BUSTER_WF_EMIT_X,
    [WF_MOP2_SITOFP_RM] = BUSTER_WF_EMIT_X,    [WF_MOP2_UITOFP] = BUSTER_WF_EMIT_X,
    [WF_MOP2_FPTOUI] = BUSTER_WF_EMIT_X,       [WF_MOP2_I128_MAKE] = BUSTER_WF_EMIT_X,
    [WF_MOP2_I128_LO] = BUSTER_WF_EMIT_X,      [WF_MOP2_I128_HI] = BUSTER_WF_EMIT_X,
    [WF_MOP2_FNEG] = BUSTER_WF_EMIT_X,         [WF_MOP2_FMA] = BUSTER_WF_EMIT_X,
    [WF_MOP2_VLOAD_PAGE] = BUSTER_WF_EMIT_X,   [WF_MOP2_VBROADCAST] = BUSTER_WF_EMIT_X,
    [WF_MOP2_VEXTRACT] = BUSTER_WF_EMIT_X,     [WF_MOP2_VINSERT] = BUSTER_WF_EMIT_X,
    [WF_MOP2_MEMMOVE] = BUSTER_WF_EMIT_X,      [WF_MOP2_MEMCPY] = BUSTER_WF_EMIT_X | BUSTER_WF_EMIT_STACK,
    [WF_MOP2_MEMSET] = BUSTER_WF_EMIT_X,
    [WF_MOP2_MASK_IN] = BUSTER_WF_EMIT_X,      [WF_MOP2_ATOMIC_LOAD] = BUSTER_WF_EMIT_X,
    [WF_MOP2_ATOMIC_STORE] = BUSTER_WF_EMIT_X, [WF_MOP2_ATOMIC_RMW] = BUSTER_WF_EMIT_X,
    [WF_MOP2_ATOMIC_CAS] = BUSTER_WF_EMIT_X,   [WF_MOP2_FENCE] = BUSTER_WF_EMIT_X,
    [WF_MOP2_CALL_REL] = BUSTER_WF_EMIT_X,     [WF_MOP2_CALL_IND] = BUSTER_WF_EMIT_X,
    [WF_MOP2_INLINE_ASM] = BUSTER_WF_EMIT_X,   [WF_MOP2_VA_START] = BUSTER_WF_EMIT_X | BUSTER_WF_EMIT_STACK,
    [WF_MOP2_VA_ARG] = BUSTER_WF_EMIT_MANY,    [WF_MOP2_VA_COPY] = BUSTER_WF_EMIT_X,
    [WF_MOP2_VA_END] = BUSTER_WF_EMIT_X,       [WF_MOP2_JMP] = BUSTER_WF_EMIT_X,
    [WF_MOP2_JCC] = BUSTER_WF_EMIT_X,          [WF_MOP2_JMP_TABLE] = BUSTER_WF_EMIT_X,
    [WF_MOP2_RET] = BUSTER_WF_EMIT_X,          [WF_MOP2_LEA_BLOCK] = BUSTER_WF_EMIT_X,
    [WF_MOP2_FILL] = BUSTER_WF_EMIT_MANY,      [WF_MOP2_COPY] = BUSTER_WF_EMIT_MANY | BUSTER_WF_EMIT_STACK,
    [WF_MOP2_RESULT] = BUSTER_WF_EMIT_X,       [WF_MOP2_WIDE] = BUSTER_WF_EMIT_MANY | BUSTER_WF_EMIT_STACK,
    [WF_MOP2_X86] = BUSTER_WF_EMIT_X,          [WF_MOP2_X86_SYS] = BUSTER_WF_EMIT_X,
    [WF_MOP2_VEC] = BUSTER_WF_EMIT_X,
};

// An unexpanded op of a function with wide values or masks, or one the scalar path doesn't know.
static BUSTER_B2_OUTLINE void wf_ke_plain(WfEmit* e, WfOptPhysMop m)
{
    const WfEmitAt slot = wf_ke_slot(e, m.disp);
    const int32_t disp = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u ? m.disp - e->bias : m.disp;
    const uint8_t moved = m.op == WF_MOP2_STORE ? m.idx_reg : m.op == WF_MOP2_SPILL_STORE ? m.src0_reg : m.dst_reg;
    const uint32_t vi = wf_ke_mover(moved, m.width, m.op == WF_MOP2_STORE);
    if (wf_ke_special[m.op & 127u] != 0u)
    {
        wf_ke_refuse(e, "an operation the scalar path doesn't expand");
    }
    else if (vi == WF_VI_NONE)
    {
        m.disp = disp;
        wf_ke_push(e, m);
    }
    else if (m.op == WF_MOP2_MOV_RR)
    {
        wf_ke_move(e, m.dst_reg, m.src0_reg, m.width);
    }
    else if (m.op == WF_MOP2_RELOAD_LOAD)
    {
        wf_ke_load(e, m.width, m.dst_reg, slot.base, slot.disp);
    }
    else if (m.op == WF_MOP2_SPILL_STORE)
    {
        wf_ke_store(e, m.width, m.src0_reg, slot.base, slot.disp);
    }
    else if (m.op == WF_MOP2_LOAD || m.op == WF_MOP2_STORE)
    {
        m.disp = disp;
        m.op = wf_vi_op(vi);
        m.cc_scale = wf_vi_cs(vi) | (m.cc_scale & BUSTER_WF_VI_CS_SCALE);
        wf_ke_push(e, m);
    }
    else
    {
        wf_ke_refuse(e, "an operation on a mask or on more than 16 bytes that isn't a move");
    }
}

// Expands op I of the COUNT at M. Returns the op after what it took.
static uint32_t wf_ke_one(WfEmit* e, const WfOptPhysMop* ops, uint32_t i, uint32_t count)
{
    uint32_t next = i + 1u;
    WfOptPhysMop m = ops[i];
    switch (m.op)
    {
        case WF_MOP2_NOP:
        case WF_MOP2_MOV_UNDEF:
        case WF_MOP2_VA_END:
            break;
        case WF_MOP2_INLINE_ASM:
            if (m.imm32 != 0)
            {
                const bool pause = m.imm32 == WF_X86_PAUSE;
                wf_ke_raw(e, pause ? 0x90F3u : 0xF4u, pause ? 2u : 1u);
            }
            break;
        case WF_MOP2_MOV_RI32:
        case WF_MOP2_MOV_RI64:
        {
            const uint64_t value = m.op == WF_MOP2_MOV_RI32 ? (uint64_t)(int64_t)m.disp
                                                            : wf_ir_aux_pack((uint32_t)m.disp, (uint32_t)m.imm32);
            if (wf_ke_is_mask(m.dst_reg))
            {
                wf_ke_mask_const(e, m.dst_reg, value, m.width);
            }
            else if (m.dst_reg >= BUSTER_WF_B2_XMM_BASE)
            {
                wf_ke_fconst(e, m.dst_reg, value, 0u, 16u);
            }
            else
            {
                wf_ke_const(e, m.dst_reg, value, m.width);
            }
            break;
        }
        case WF_MOP2_MOV_FCONST:
            if (m.width > 16u)
            {
                wf_ke_wide_const(e, m.dst_reg, &e->fn->const_pool[(uint32_t)m.disp], (uint32_t)m.imm32, m.width);
            }
            else if (m.width == 16u)
            {
                const WfOptConst128 c = e->fn->const_pool[(uint32_t)m.disp];
                wf_ke_fconst(e, m.dst_reg, c.lo, c.hi, 16u);
            }
            else
            {
                wf_ke_fconst(e, m.dst_reg, wf_ir_aux_pack((uint32_t)m.disp, (uint32_t)m.imm32), 0u, m.width);
            }
            break;
        case WF_MOP2_LEA_BLOCK:
            m.op = WF_MACH_LEA_LABEL;
            m.disp = (int32_t)e->block_label[(uint32_t)m.imm32];
            m.imm32 = 0;
            e->has_lea_label = true;
            wf_ke_push(e, m);
            break;
        case WF_MOP2_XCHG_RR:
            wf_ke_swap(e, m.dst_reg, m.src0_reg, m.width);
            break;
        case WF_MOP2_ARG_MOV:
            next = wf_ke_args(e, ops, i, count);
            break;
        case WF_MOP2_STK_ARG:
            wf_ke_store(e, m.src0_reg < BUSTER_WF_B2_XMM_BASE ? 8u : m.width, m.src0_reg, BUSTER_WF_EMIT_RSP, m.disp);
            break;
        case WF_MOP2_PARAM_IN:
            wf_ke_refuse(e, "a parameter is read after other code");
            break;
        case WF_MOP2_ALL_DYN:
            wf_ke_alloca(e, m);
            break;
        case WF_MOP2_SHLX:
        case WF_MOP2_SHRX:
        case WF_MOP2_SARX:
            wf_ke_shift(e, m);
            break;
        case WF_MOP2_IDIV:
        case WF_MOP2_UDIV:
        case WF_MOP2_IREM:
        case WF_MOP2_UREM:
            wf_ke_divide(e, m);
            break;
        case WF_MOP2_SETCC:
            wf_ke_setcc(e, m);
            break;
        case WF_MOP2_CMOVCC:
            wf_ke_cmov(e, m);
            break;
        case WF_MOP2_SITOFP_RR:
        case WF_MOP2_SITOFP_RM:
            // The conversion keeps the register's upper bytes, which would make it wait for whoever wrote them.
            wf_ke_rr(e, WF_MACH_XORPS_ZERO, 16u, m.dst_reg, m.dst_reg, BUSTER_WF_EMIT_NONE);
            m.disp = (m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u ? m.disp - e->bias : m.disp;
            wf_ke_push(e, m);
            break;
        case WF_MOP2_FNEG:
            wf_ke_fneg(e, m);
            break;
        case WF_MOP2_COPY:
            wf_ke_copy(e, m);
            break;
        case WF_MOP2_FILL:
            wf_ke_fill(e, m);
            break;
        case WF_MOP2_MEMCPY:
        case WF_MOP2_MEMMOVE:
        case WF_MOP2_MEMSET:
            wf_ke_memory_call(e, m);
            break;
        case WF_MOP2_ATOMIC_LOAD:
            wf_ke_load(e, m.width, m.dst_reg, m.src0_reg, 0);
            break;
        case WF_MOP2_ATOMIC_STORE:
            wf_ke_store(e, m.width, m.src1_reg, m.src0_reg, 0); // every store of x86 is a release
            break;
        case WF_MOP2_ATOMIC_RMW:
            wf_ke_rmw(e, m);
            break;
        case WF_MOP2_ATOMIC_CAS:
            wf_ke_cas(e, m);
            break;
        case WF_MOP2_FENCE:
            wf_ke_raw(e, 0xF0AE0Fu, 3u);
            break;
        case WF_MOP2_RESULT:
            if (BUSTER_LIKELY((m.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && (m.flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u))
            {
                wf_ke_result(e, m);
            }
            else
            {
                next = wf_ke_results(e, ops, i, count);
            }
            break;
        case WF_MOP2_WIDE:
            wf_ke_wide(e, m);
            break;
        case WF_MOP2_X86:
            wf_ke_x86(e, m);
            break;
        case WF_MOP2_X86_SYS:
            wf_ke_x86_sys(e, m);
            break;
        case WF_MOP2_VEC:
            wf_ke_vec(e, m);
            break;
        case WF_MOP2_MASK_IN:
            wf_ke_mask_in(e, m);
            break;
        case WF_MOP2_I128_MAKE:
            wf_ke_join(e, m.dst_reg, m.src0_reg, m.src1_reg, -(int32_t)e->scratch);
            break;
        case WF_MOP2_I128_LO:
            wf_ke_move(e, m.dst_reg, m.src0_reg, 8u);
            break;
        case WF_MOP2_I128_HI:
            wf_ke_high_half(e, m.dst_reg, m.src0_reg);
            break;
        case WF_MOP2_VA_START:
            wf_ke_va_start(e, m);
            break;
        case WF_MOP2_VA_ARG:
            wf_ke_va_arg(e, m);
            break;
        case WF_MOP2_VA_COPY:
            wf_ke_va_copy(e, m);
            break;
        case WF_MOP2_CALL_REL:
        case WF_MOP2_CALL_IND:
            if (m.op == WF_MOP2_CALL_IND && (m.cc_scale & 15u) != 0u && m.src0_reg == BUSTER_WF_EMIT_RAX && e->callee == BUSTER_WF_EMIT_NONE)
            {
                wf_ke_move(e, BUSTER_WF_B2_GPR_R11, m.src0_reg, 8u);
                e->callee = BUSTER_WF_B2_GPR_R11;
            }
            if ((m.cc_scale & BUSTER_WF_B2_CALL_KERNEL) != 0u)
            {
                // Its operands are in their registers, and K-RA has the result in rax. The kernel keeps the vector registers whole.
                wf_ke_raw(e, 0x050Fu, 2u);
            }
            else
            {
                wf_ke_call_op(e, m);
            }
            break;
        case WF_MOP2_RET:
            wf_ke_return(e, m);
            break;
        case WF_MOP2_HOME_MOV:
            wf_ke_refuse(e, "a home's move that K-RA left");
            break;
        default:
            wf_ke_plain(e, m);
            break;
    }
    return next;
}

static void wf_ke_ops(WfEmit* e, const WfOptPhysMop* m, uint32_t count)
{
    const __m512i v_lo = _mm512_load_si512((const void*)wf_ke_special);
    const __m512i v_hi = _mm512_load_si512((const void*)(wf_ke_special + 64));
    const __m512i v_bias = _mm512_set1_epi32(-e->bias);
    const __m512i v_frame = _mm512_set1_epi32((int)((uint32_t)BUSTER_WF_PMOP_F_MEM_FRAME << 24));
    const bool check_each = e->check_each;
    for (uint32_t i = 0u; i < count && e->refused == NULL;)
    {
        const uint32_t at = e->op_count;
        if (at + 4u > e->op_cap)
        {
            wf_ke_refuse(e, "the op buffer is full");
        }
        else
        {
            const uint32_t n = count - i < 4u ? count - i : 4u;
            uint32_t plain = 0u;
            if (!check_each && wf_ke_special[m[i].op & 127u] == 0u)
            {
                const __mmask8 lanes = (__mmask8)((1u << (2u * n)) - 1u);
                const __m512i v = _mm512_maskz_loadu_epi64(lanes, (const void*)(m + i));
                const __m512i kind = _mm512_permutex2var_epi8(v_lo, v, v_hi);
                const __mmask16 marked = _mm512_mask_test_epi32_mask((__mmask16)0x1111u, kind, _mm512_set1_epi32(0xFF));
                const __mmask16 framed = _mm512_mask_test_epi32_mask((__mmask16)0x1111u, v, v_frame);
                // Zeroed lanes are NOPs, themselves marked. The last bit stops a full group of plain ops.
                plain = (uint32_t)__builtin_ctz(marked | 0x10000u) / 4u;
                _mm512_storeu_si512((void*)(e->ops + at), _mm512_mask_add_epi32(v, (__mmask16)(framed << 2), v, v_bias));
                e->op_count = at + plain;
                i += plain;
            }
            i = plain < n ? wf_ke_one(e, m, i, count) : i;
        }
    }
}

// Whether op I of the COUNT at M is the address of an aggregate parameter's copy on its way to a spill slot.
static bool wf_ke_address_spills(const WfOptPhysMop* m, uint32_t i, uint32_t count)
{
    return m[i].op == WF_MOP2_LEA_FRAME && i + 1u < count && m[i + 1u].op == WF_MOP2_SPILL_STORE && m[i + 1u].src0_reg == m[i].dst_reg;
}

// The ops at the start of the first block that make the parameters: every PARAM_IN, and after one that copies an aggregate
// the copy's address, which may go to a spill slot.
static uint32_t wf_ke_param_ops(const WfOptPhysMop* m, uint32_t count)
{
    uint32_t end = 0u;
    while (end < count && m[end].op == WF_MOP2_PARAM_IN)
    {
        const uint32_t next = end + 1u;
        const bool addressed = m[end].flags == BUSTER_WF_PMOP_F_MEM_FRAME && next < count && m[next].op == WF_MOP2_LEA_FRAME &&
                               m[next].disp == m[end].disp;
        end = !addressed ? next : wf_ke_address_spills(m, next, count) ? next + 2u : next + 1u;
    }
    return end;
}

// A do-while can put its test in a block of its own. Only look through a fallthrough from the block just
// emitted, with no other way into the test and no edge moves between it and the result.
static const WfOptPhysMop* wf_ke_fallthrough_result(const WfEmit* e, uint32_t previous)
{
    const WfOptBlock* const blk = &e->fn->blocks[e->cur_bb];
    const WfOptPhysMop* result = NULL;
    if (blk->pred_count == 1u && e->fn->preds[blk->pred_off] == previous && (blk->flags & BUSTER_WF_BB_ADDR_TAKEN) == 0u)
    {
        const uint32_t count = e->b2->bb_pmop_cnt[previous];
        const WfOptPhysMop* const m = e->b2->pmops + e->b2->bb_pmop_off[previous];
        if (count >= 2u && m[count - 1u].op == WF_MOP2_JMP && wf_ke_edge_count(e, e->fn->blocks[previous].succ_off) == 0u)
        {
            result = &m[count - 2u];
        }
    }
    return result;
}

// Check the adjacent body ops after allocation. JE and JNE read only ZF. A folded load in the arithmetic is
// fine, but a memory operand in the test is a separate read, even if its base is the same register.
static bool wf_ke_redundant_test(const WfOptPhysMop* result, const WfOptPhysMop* test, uint8_t cc)
{
    const bool zero = (test->op == WF_MOP2_TEST_RR && test->src0_reg == test->src1_reg && test->flags == 0u) ||
                      (test->op == WF_MOP2_CMP_RI && test->disp == 0 && test->flags == BUSTER_WF_PMOP_F_HAS_IMM);
    const uint8_t width = result->width;
    const bool same = result->dst_reg < BUSTER_WF_B2_XMM_BASE && result->dst_reg == test->src0_reg && width == test->width;
    bool reuse = false;
    if (zero && same && (cc == BUSTER_WF_EMIT_CC_E || cc == BUSTER_WF_EMIT_CC_NE))
    {
        // K-Enc computes narrow ALU results and SHL in 32 bits. Only SHR and SAR use the actual narrow width.
        const bool full = width == 4u || width == 8u;
        const uint8_t op = result->op;
        if (op == WF_MOP2_SHL_RI || op == WF_MOP2_SHR_RI || op == WF_MOP2_SAR_RI)
        {
            // A zero effective count preserves the old flags. A variable count can be zero, and BMI2 shifts never set ZF.
            const uint32_t count = (uint32_t)result->disp & (width == 8u ? 63u : 31u);
            const bool narrow_right = op != WF_MOP2_SHL_RI && (width == 1u || width == 2u);
            reuse = result->flags == BUSTER_WF_PMOP_F_HAS_IMM && count != 0u && (full || narrow_right);
        }
        else
        {
            // Register, immediate and folded-load forms. IMUL between SUB and AND leaves ZF undefined.
            reuse = full && ((op >= WF_MOP2_ADD_RR && op <= WF_MOP2_SUB_RM) ||
                             (op >= WF_MOP2_AND_RR && op <= WF_MOP2_XOR_RM) || op == WF_MOP2_NEG);
        }
    }
    return reuse;
}

static void wf_ke_block(WfEmit* e, WfOptIrArena* arena, uint32_t b, uint32_t first)
{
    const WfOptFunc* const fn = e->fn;
    const WfOptBlock* const blk = &fn->blocks[b];
    const WfOptPhysMop* const m = e->b2->pmops + e->b2->bb_pmop_off[b];
    const uint32_t count = e->b2->bb_pmop_cnt[b];
    const uint32_t previous = e->cur_bb;
    e->cur_bb = b;
    wf_ke_place(e, b);
    // K-RA makes edge moves only for the target's phis.
    if (blk->phi_count != 0u && blk->pred_count == 1u && e->b2->edge_mop_count != 0u)
    {
        // The moves of the edge into it, when its source has other successors and so could not make them.
        const WfOptBlock* const pred = &fn->blocks[fn->preds[blk->pred_off]];
        for (uint32_t s = pred->succ_off; s < pred->succ_off + pred->succ_count && pred->succ_count > 1u; s += 1u)
        {
            if (fn->succs[s] == b)
            {
                wf_ke_edge_moves(e, s);
            }
        }
    }
    // The branch that ends the block, whose edges may have moves. One anywhere else is refused as an unknown operation.
    const WfOptPhysMop last = count > first ? m[count - 1u] : (WfOptPhysMop){ .op = WF_MOP2_NOP };
    const bool branches = last.op == WF_MOP2_JMP || last.op == WF_MOP2_JCC || last.op == WF_MOP2_JMP_TABLE;
    uint32_t body = count - first - (branches ? 1u : 0u);
    if (last.op == WF_MOP2_JCC && body != 0u)
    {
        const WfOptPhysMop* const result = body >= 2u ? &m[count - 3u] : wf_ke_fallthrough_result(e, previous);
        if (result != NULL && wf_ke_redundant_test(result, &m[count - 2u], wf_b2_unpack_cc(last.cc_scale)))
        {
            body -= 1u;
        }
    }
    if (body != 0u)
    {
        wf_ke_ops(e, m + first, body);
    }
    if (e->refused == NULL && last.op == WF_MOP2_JMP)
    {
        // A block with one successor makes that edge's moves itself.
        wf_ke_edge_moves(e, blk->succ_off);
        const uint32_t target = fn->succs[blk->succ_off];
        const WfOptPhysMop* const there = e->b2->pmops + e->b2->bb_pmop_off[target];
        // A computed goto's block that only jumps: the moves have put the address where it expects it, so that jump goes here (#6534).
        // The block stays for the ways that fall into it and for references to its label.
        if (fn->ind_target_count != 0u && target != e->next_label && e->b2->bb_pmop_cnt[target] == 1u && there->op == WF_MOP2_JMP_IND)
        {
            wf_ke_ops(e, there, 1u);
        }
        else
        {
            wf_ke_way_on(e, target);
        }
    }
    else if (e->refused == NULL && last.op == WF_MOP2_JCC)
    {
        wf_ke_cond(e, wf_b2_unpack_cc(last.cc_scale));
    }
    else if (e->refused == NULL && last.op == WF_MOP2_JMP_TABLE)
    {
        wf_ke_switch(e, arena, last);
    }
}

// ---------------------------------------------------------------------------
// Thread-local objects
// ---------------------------------------------------------------------------

// Up to here a thread-local object is named like any other, [sym + disp]. Its place depends on the thread, whose pointer %fs:0
// holds, and on who defines it:
//   - This unit: the linker knows its distance from the pointer (local-exec). An operand is %fs:sym@tpoff+disp, and the
//     address is the pointer plus the distance.
//   - Another one, maybe a shared library: the loader writes the distance to the global offset table (initial-exec), and it
//     takes a register to use it.
// Only moves and lea are added, since a comparison's flags may still be needed.

#define BUSTER_WF_EMIT_THREAD_OPS 6u // the most that one op becomes

// Where M has the base of its memory operand (compiler/opt/x86_64/enc.h), or NULL for an operation that no symbol goes into.
// None of these uses a register that its fields don't name.
static uint8_t* wf_ke_thread_base(WfOptPhysMop* m)
{
    uint8_t* base = NULL;
    switch (m->op)
    {
        case WF_MOP2_LEA_RIP:
        case WF_MOP2_LOAD:
        case WF_MOP2_STORE:
        case WF_MOP2_RMW_ADD:
        case WF_MOP2_RMW_SUB:
        case WF_MOP2_RMW_AND:
        case WF_MOP2_RMW_OR:
        case WF_MOP2_RMW_XOR:
        case WF_MOP2_ZEXT_RM:
        case WF_MOP2_SEXT_RM:
        case WF_MOP2_FPEXT_RM:
        case WF_MOP2_SITOFP_RM:
            base = &m->src0_reg;
            break;
        case WF_MOP2_ADD_RM:
        case WF_MOP2_SUB_RM:
        case WF_MOP2_MUL_RM:
        case WF_MOP2_AND_RM:
        case WF_MOP2_OR_RM:
        case WF_MOP2_XOR_RM:
        case WF_MOP2_CMP_RM:
        case WF_MOP2_UCOMIS_RM:
        case WF_MOP2_FADD_RM:
        case WF_MOP2_FSUB_RM:
        case WF_MOP2_FMUL_RM:
        case WF_MOP2_FDIV_RM:
            base = &m->src1_reg;
            break;
        default:
        {
            const uint32_t vi = m->op >= BUSTER_WF_VI_OP ? wf_vi_of(m->op, m->cc_scale) : (uint32_t)WF_VI_COUNT;
            base = vi == WF_VI_LOAD_Q || vi == WF_VI_STORE_Q || vi == WF_VI_K_MOV || vi == WF_VI_K_STORE ? &m->src0_reg : NULL;
            break;
        }
    }
    return base;
}

static uint32_t wf_ke_general(uint8_t reg)
{
    return reg < BUSTER_WF_B2_XMM_BASE ? UINT32_C(1) << reg : 0u;
}

// The general registers that M's fields name.
static uint32_t wf_ke_named(const WfOptPhysMop* m)
{
    return wf_ke_general(m->dst_reg) | wf_ke_general(m->src0_reg) | wf_ke_general(m->src1_reg) | wf_ke_general(m->idx_reg);
}

// The next op's memory operand is from the thread pointer on.
static void wf_ke_fs(WfEmit* e)
{
    wf_ke_raw(e, 0x64u, 1u);
}

// mov %fs:0, DST
static void wf_ke_thread_pointer(WfEmit* e, uint8_t dst)
{
    const uint64_t rex = 0x48u | ((uint32_t)(dst >> 3) << 2);
    const uint64_t modrm = 0x04u | ((uint32_t)(dst & 7u) << 3);
    wf_ke_fs(e);
    wf_ke_raw(e, rex | (0x8Bu << 8) | (modrm << 16) | (UINT64_C(0x25) << 24), 8u);
}

// M, whose operand is a thread-local object that this unit defines.
static void wf_ke_thread_own(WfEmit* e, WfOptPhysMop m)
{
    if (m.op == WF_MOP2_LEA_RIP)
    {
        wf_ke_thread_pointer(e, m.dst_reg);
        m.src0_reg = m.dst_reg;
    }
    else
    {
        wf_ke_fs(e);
    }
    m.flags |= BUSTER_WF_ENC_F_MEM_TPOFF;
    wf_ke_push(e, m);
}

// M, whose operand is a thread-local object from outside. The distance goes into the register that M fills, or else into one
// that the function never uses, of SPARE, or one that is put back after it.
static void wf_ke_thread_other(WfEmit* e, WfOptPhysMop m, uint32_t spare)
{
    const bool address = m.op == WF_MOP2_LEA_RIP;
    const bool fills = address || (m.dst_reg < BUSTER_WF_B2_XMM_BASE &&
                                   (m.op == WF_MOP2_LOAD || m.op == WF_MOP2_ZEXT_RM || m.op == WF_MOP2_SEXT_RM));
    const uint32_t taken = wf_ke_named(&m) | (UINT32_C(1) << BUSTER_WF_EMIT_RSP) | (UINT32_C(1) << BUSTER_WF_EMIT_RBP);
    const bool borrows = (address || !fills) && spare == 0u;
    const uint8_t extra = (uint8_t)__builtin_ctz(spare != 0u ? spare : ~taken);
    const uint8_t distance = fills ? m.dst_reg : extra;
    WfOptPhysMop slot = wf_ke_mop(WF_MOP2_LOAD, 8u, distance, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
    slot.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
    slot.imm32 = (int32_t)((uint32_t)m.imm32 | BUSTER_WF_EMIT_SYM_GOTTPOFF);
    if (borrows)
    {
        wf_ke_rr(e, WF_MACH_PUSH, 8u, BUSTER_WF_EMIT_NONE, extra, BUSTER_WF_EMIT_NONE);
        wf_ke_note_eh_borrow_cold(e, WF_EMIT_EH_REG_AT_RSP, extra);
    }
    wf_ke_push(e, slot);
    m.imm32 = 0;
    if (address)
    {
        wf_ke_thread_pointer(e, extra);
        m.op = WF_MOP2_LEA_SIB;
        m.flags = 0u;
        m.src0_reg = distance;
        m.src1_reg = extra;
    }
    else
    {
        wf_ke_fs(e);
        m.flags &= (uint8_t)~BUSTER_WF_PMOP_F_MEM_RIP;
        *wf_ke_thread_base(&m) = distance;
    }
    wf_ke_push(e, m);
    if (borrows)
    {
        wf_ke_rr(e, WF_MACH_POP, 8u, extra, BUSTER_WF_EMIT_NONE, BUSTER_WF_EMIT_NONE);
        wf_ke_note_eh_borrow_cold(e, WF_EMIT_EH_REG_RESTORE, extra);
    }
}

// The ops of the stream whose memory operand is a thread-local object, in AT. Returns how many.
static uint32_t wf_ke_thread_find(const WfEmit* e, uint32_t* at)
{
    const uint32_t symbol = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
    const __m512i v_symbol = _mm512_set1_epi32((int)(symbol << 24));
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < e->op_count; i += 4u)
    {
        const uint32_t n = e->op_count - i < 4u ? e->op_count - i : 4u;
        const __m512i v = _mm512_maskz_loadu_epi64((__mmask8)((1u << (2u * n)) - 1u), (const void*)(e->ops + i));
        uint32_t left = _mm512_mask_cmpeq_epi32_mask((__mmask16)0x1111u, _mm512_and_si512(v, v_symbol), v_symbol);
        while (left != 0u)
        {
            const uint32_t k = i + (uint32_t)__builtin_ctz(left) / 4u;
            const uint32_t sym = (uint32_t)e->ops[k].imm32;
            const bool local = e->ops[k].op != WF_MACH_LEA_LABEL && sym < e->mod->sym_count &&
                               (e->mod->syms[sym].flags & BUSTER_WF_IR_SYM_TLS) != 0u;
            at[count] = k;
            count += local ? 1u : 0u;
            left &= left - 1u;
        }
    }
    return count;
}

// The caller-saved registers that nothing in the stream names. The ones that an instruction may use without naming them,
// rax, rcx and rdx, are not among them.
static uint32_t wf_ke_thread_spare(const WfEmit* e)
{
    uint32_t used = e->raw_regs;
    for (uint32_t i = 0u; i < e->op_count; i += 1u)
    {
        used |= wf_ke_named(&e->ops[i]);
    }
    return (uint32_t)BUSTER_WF_B2_GPR_CALLER_MASK & ~used &
           ~((UINT32_C(1) << BUSTER_WF_EMIT_RAX) | (UINT32_C(1) << BUSTER_WF_B2_GPR_RCX) | (UINT32_C(1) << BUSTER_WF_B2_GPR_RDX));
}

// Rewrites the finished stream for the thread-local objects in it, and moves the labels along.
static void wf_ke_thread_locals(WfEmit* e, WfOptIrArena* arena)
{
    const WfOptPhysMop* const ops = e->ops;
    const uint32_t op_count = e->op_count;
    uint32_t* const at = (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)op_count + 1u) * sizeof(uint32_t), 64u);
    const uint32_t count = at != NULL ? wf_ke_thread_find(e, at) : 0u;
    if (at == NULL)
    {
        wf_ke_refuse(e, "no memory to emit it");
    }
    else if (count != 0u)
    {
        const uint32_t cap = op_count + count * BUSTER_WF_EMIT_THREAD_OPS;
        const uint32_t spare = wf_ke_thread_spare(e);
        const uint32_t old_eh = e->out->eh_event_count;
        uint32_t* const moved = (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)op_count + 1u) * sizeof(uint32_t), 64u);
        e->ops = (WfOptPhysMop*)wf_opt_ir_arena_alloc(arena, (size_t)cap * sizeof(WfOptPhysMop), 64u);
        e->op_count = 0u;
        e->op_cap = cap;
        if (moved == NULL || e->ops == NULL)
        {
            wf_ke_refuse(e, "no memory to emit it");
        }
        uint32_t from = 0u;
        for (uint32_t k = 0u; k <= count && e->refused == NULL; k += 1u)
        {
            const uint32_t to = k < count ? at[k] : op_count;
            memcpy(e->ops + e->op_count, ops + from, (size_t)(to - from) * sizeof(WfOptPhysMop));
            for (uint32_t i = from; i <= to; i += 1u)
            {
                moved[i] = e->op_count + (i - from);
            }
            e->op_count += to - from;
            from = to + 1u;
            if (k < count)
            {
                WfOptPhysMop m = ops[to];
                const uint8_t* const base = wf_ke_thread_base(&m);
                if (base == NULL || *base != BUSTER_WF_EMIT_NONE)
                {
                    wf_ke_refuse(e, "an operand that is a thread-local object, in an operation that takes none");
                }
                else if (e->mod->syms[(uint32_t)m.imm32].kind == WF_IR_SYM_GLOBAL_EXTERN)
                {
                    wf_ke_thread_other(e, m, spare);
                }
                else
                {
                    wf_ke_thread_own(e, m);
                }
            }
        }
        for (uint32_t l = 0u; l < e->label_count && e->refused == NULL; l += 1u)
        {
            e->out->label_op[l] = moved[e->out->label_op[l]];
        }
        for (uint32_t i = 0u; i < old_eh && e->refused == NULL; i += 1u)
        {
            e->out->eh_events[i].op_idx = moved[e->out->eh_events[i].op_idx];
        }
    }
}

// What call row I's descriptors ask for: the largest alignment among its arguments on the stack, and a vzeroupper somewhere after
// a result of more than 16 bytes in a register.
static void wf_ke_call_needs(WfEmit* e, uint32_t i)
{
    const WfOptFunc* const fn = e->fn;
    const uint32_t first = fn->aux[i].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
    const uint32_t* const args = fn->call_args + wf_ir_aux_lo(fn->aux[i].imm_u64);
    const bool returns_agg = first != 0u && fn->insts[i].ty == WF_IR_TY_AGG;
    e->dirty = e->dirty || (returns_agg && wf_ir_abi_part_bytes((uint32_t)fn->const_pool[first - 1u].hi) > 16u);
    uint32_t next = first - 1u + (returns_agg ? 1u : 0u);
    for (uint32_t k = 0u; k < wf_ir_aux_hi(fn->aux[i].imm_u64) && first != 0u; k += 1u)
    {
        if (wf_ke_type(fn, args[k]) == WF_IR_TY_AGG)
        {
            const uint32_t own = wf_ir_abi_align((uint32_t)fn->const_pool[next].hi);
            e->stack_align = own > e->stack_align ? own : e->stack_align;
            next += 1u;
        }
    }
}

// What the COUNT ops at M that have more than 16 bytes ask for: rsp's alignment for an argument on the stack, and a vzeroupper before
// calls and returns if one writes to one of xmm0 to xmm15. A call names xmm0 for its result, used or not, and a parameter without a
// register goes to its slot through free_vector (wf_ke_params). Returns whether an alloca is among the ops.
static bool wf_ke_wide_ops(WfEmit* e, const WfOptPhysMop* m, uint32_t count)
{
    const __m512i v_wide = _mm512_set1_epi32(0xE000);
    const __m512i v_op = _mm512_set1_epi32(0xFF);
    const __m512i v_alloca = _mm512_set1_epi32(WF_MOP2_ALL_DYN);
    bool moves = false;
    for (uint32_t i = 0u; i < count; i += 4u)
    {
        const uint32_t n = count - i < 4u ? count - i : 4u;
        const __m512i v = _mm512_maskz_loadu_epi64((__mmask8)((1u << (2u * n)) - 1u), (const void*)(m + i));
        moves = moves || _mm512_mask_cmpeq_epi32_mask((__mmask16)0x1111u, _mm512_and_si512(v, v_op), v_alloca) != 0u;
        for (uint32_t todo = _mm512_mask_test_epi32_mask((__mmask16)0x1111u, v, v_wide); todo != 0u; todo &= todo - 1u)
        {
            const WfOptPhysMop* const w = &m[i + (uint32_t)__builtin_ctz(todo) / 4u];
            const bool to_slot = w->op == WF_MOP2_PARAM_IN && w->dst_reg == BUSTER_WF_EMIT_NONE;
            const uint8_t to = w->op == WF_MOP2_ARG_MOV                                       ? w->cc_scale & 31u
                               : w->op == WF_MOP2_RESULT && w->dst_reg == BUSTER_WF_EMIT_NONE ? w->cc_scale
                               : to_slot                                                      ? e->free_vector
                                                                                              : w->dst_reg;
            e->dirty = e->dirty || (to >= BUSTER_WF_B2_XMM_BASE && to < BUSTER_WF_B2_XMM_BASE + 16u);
            e->stack_align = w->op == WF_MOP2_STK_ARG && w->width > e->stack_align ? w->width : e->stack_align;
        }
    }
    return moves;
}

// Finds out what the function's wide ops ask for, and gives B2's wide spill slots their place: right above the outgoing arguments,
// where rsp's alignment is theirs too, or, when an alloca moves rsp, below everything else in the frame, which has only 16 bytes'
// alignment.
static BUSTER_B2_OUTLINE void wf_ke_wide_needs(WfEmit* e)
{
    const uint32_t size = e->b2->wide_bytes;
    const uint32_t bytes = size * e->b2->wide_slot_count;
    const bool moves = wf_ke_wide_ops(e, e->b2->pmops, e->b2->pmop_count);
    (void)wf_ke_wide_ops(e, e->b2->edge_mops, e->b2->edge_mop_count);
    e->frame += bytes;
    if (moves)
    {
        e->slots_base = BUSTER_WF_EMIT_RBP;
        e->slots_at = -(int32_t)e->frame;
    }
    else if (bytes != 0u)
    {
        e->outgoing = (e->outgoing + size - 1u) & ~(size - 1u);
        e->stack_align = size > e->stack_align ? size : e->stack_align;
        e->slots_base = BUSTER_WF_EMIT_RSP;
        e->slots_at = (int32_t)e->outgoing;
    }
}

typedef struct WfEmitNeeds WfEmitNeeds;
struct WfEmitNeeds
{
    uint32_t expansions;
    uint32_t outgoing;
    bool va_starts;
    bool pairs;
};

// The end of an outgoing stack argument. A conversion from long double to __int128 passes its operand on the stack.
static uint32_t wf_ke_stack_end(const WfOptPhysMop* m)
{
    uint32_t size = 0u;
    if (m->op == WF_MOP2_STK_ARG)
    {
        size = m->width > 8u ? m->width : 8u;
    }
    else if ((m->op == WF_MOP2_COPY || m->op == WF_MOP2_MEMCPY) && (m->cc_scale & BUSTER_WF_B2_OUTGOING) != 0u)
    {
        const uint32_t bytes = wf_b2_copy_frame_bytes(m->cc_scale);
        size = bytes != 0u ? bytes : (uint32_t)m->imm32;
    }
    return size != 0u ? wf_b2_frame_add((uint32_t)m->disp, size, 1u) : m->op == WF_MOP2_WIDE ? 16u : 0u;
}

// Count expansions from sixteen op headers at once. Only the STACK lanes need a closer look.
static WfEmitNeeds wf_ke_needs(const WfOptPhysMop* ops, uint32_t count)
{
    WfEmitNeeds needs = { 0 };
    const __m512i lo = _mm512_load_si512((const void*)wf_ke_special);
    const __m512i hi = _mm512_load_si512((const void*)(wf_ke_special + 64));
    const __m512i even64 = _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14);
    const __m512i even32 = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
    const __m512i pair = _mm512_set1_epi32(WF_MOP2_PARAM_IN | (16u << 8));
    __m512i sums = _mm512_setzero_si512();
    for (uint32_t i = 0u; i < count;)
    {
        const uint32_t n = count - i < 16u ? count - i : 16u;
        const __mmask16 valid = (__mmask16)((1u << n) - 1u);
        const WfOptPhysMop* const p = ops + i;
        const __m512i a = _mm512_permutex2var_epi64(wf_b2_soa_load4(p, 0u, n), even64, wf_b2_soa_load4(p, 4u, n));
        const __m512i b = _mm512_permutex2var_epi64(wf_b2_soa_load4(p, 8u, n), even64, wf_b2_soa_load4(p, 12u, n));
        // The first dword of each row starts with op and width. Only the low byte of each lookup result is used.
        const __m512i headers = _mm512_permutex2var_epi32(a, even32, b);
        const __m512i kind = _mm512_permutex2var_epi8(lo, headers, hi);
        sums = _mm512_mask_add_epi32(sums, valid, sums, _mm512_and_si512(kind, _mm512_set1_epi32(3)));
        needs.pairs |= _mm512_cmpeq_epi32_mask(_mm512_and_si512(headers, _mm512_set1_epi32(0xFFFF)), pair) != 0u;
        uint32_t stack = _mm512_mask_test_epi32_mask(valid, kind, _mm512_set1_epi32(BUSTER_WF_EMIT_STACK));
        for (; stack != 0u; stack &= stack - 1u)
        {
            const WfOptPhysMop* const m = p + (uint32_t)__builtin_ctz(stack);
            const uint32_t end = wf_ke_stack_end(m);
            needs.outgoing = end > needs.outgoing ? end : needs.outgoing;
            needs.va_starts |= m->op == WF_MOP2_VA_START;
        }
        i += n;
    }
    needs.expansions = (uint32_t)_mm512_reduce_add_epi32(sums);
    return needs;
}

#define BUSTER_WF_EMIT_LOOPS 1024 // that are turned in a function

// The last place in ORDER of the loop whose header B is at START, or START if B is no header. K-LiveDCE has the blocks of a loop next to
// each other, its header first. Those of a loop inside it can stand behind its last jump back, and are deeper than B.
static uint32_t wf_ke_loop_end(const WfOptFunc* fn, const WfOptB2FuncOut* b2, uint32_t b, uint32_t start, uint32_t* latches)
{
    const WfOptBlock* const blk = &fn->blocks[b];
    uint32_t end = start;
    *latches = 0;
    for (uint32_t p = blk->pred_off; p < blk->pred_off + blk->pred_count; p += 1)
    {
        const uint32_t from = b2->rpo_num[fn->preds[p]];
        const bool back = from != UINT32_MAX && from >= start;
        end = back && from > end ? from : end;
        *latches += back ? 1 : 0;
    }
    while (*latches != 0 && end + 1 < b2->rpo_count && b2->loop_depth[b2->rpo_order[end + 1]] > b2->loop_depth[b])
    {
        end += 1;
    }
    return end;
}

// Whether block B, which is at place AT of a loop from START to END, ends with a test that leaves the loop or goes on to the block behind it.
static bool wf_ke_leaves(const WfOptFunc* fn, const WfOptB2FuncOut* b2, const uint32_t* order, uint32_t start, uint32_t end, uint32_t at)
{
    const WfOptBlock* const blk = &fn->blocks[order[at]];
    bool leaves = false;
    if (blk->succ_count == 2)
    {
        // Turning the loops inside this one changes places, but not which blocks are between START and END.
        const uint32_t yes = b2->rpo_num[fn->succs[blk->succ_off]] - start;
        const uint32_t no = b2->rpo_num[fn->succs[blk->succ_off + 1]] - start;
        leaves = (yes <= end - start) != (no <= end - start);
    }
    return leaves;
}

// The order of FN's blocks in the code (#6076). A loop is turned so that the block that decides whether there is another turn is the last one: a turn then
// takes one jump, backward, and the loop is left by falling out of it. Control enters by a jump, which the test at the top would have saved. The blocks of a turned
// loop stand together where its header was. All others stay in the order that K-LiveDCE found, which has the way out of a loop behind its header: a loop that
// can't be turned is often a rare way back in code that runs once.
static BUSTER_B2_OUTLINE const uint32_t* wf_ke_turned(WfOptIrArena* arena, const WfOptFunc* fn, const WfOptB2FuncOut* b2)
{
    const uint32_t n = b2->rpo_count;
    // First, where it is aligned, since it has the headers' bits before anything else.
    uint32_t* const spare = (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)n * 4 + 1) * sizeof(*spare), 64);
    const uint32_t* turned_order = b2->layout;
    if (spare != NULL)
    {
        uint32_t turned = 0;
        uint32_t* const order = spare + n;
        uint32_t* const last_of = order + n; // for the place of a turned loop's header in the order of B2, its last block's. 0 for the others
        // The headers are the places that a jump leads back to. Most blocks have one or two ways on.
        uint64_t* const heads = (uint64_t*)(void*)spare;
        uint32_t left = 0;
        memset(heads, 0, ((size_t)n + 63) / 64 * sizeof(*heads));
        for (uint32_t ri = 0; ri < n; ri += 1)
        {
            const WfOptBlock* const blk = &fn->blocks[b2->rpo_order[ri]];
            // A block without a way on looks at some other edge, and one with one way twice at it: whether there are one or two is nothing to foresee.
            const uint32_t s0 = blk->succ_off < fn->succ_count ? blk->succ_off : 0;
            const uint32_t to = b2->rpo_num[fn->succs[s0]];
            const uint32_t too = b2->rpo_num[fn->succs[__builtin_unpredictable(blk->succ_count > 1) ? s0 + 1 : s0]];
            const uint64_t is = blk->succ_count != 0 ? 1 : 0;
            heads[to < n ? to >> 6 : 0] |= (is & (uint64_t)(to <= ri)) << (to & 63);
            heads[too < n ? too >> 6 : 0] |= (is & (uint64_t)(too <= ri)) << (too & 63);
            for (uint32_t s = 2; BUSTER_UNLIKELY(s < blk->succ_count); s += 1)
            {
                const uint32_t other = b2->rpo_num[fn->succs[blk->succ_off + s]];
                heads[other >> 6] |= (uint64_t)(other <= ri) << (other & 63);
            }
        }
        uint32_t starts[BUSTER_WF_EMIT_LOOPS];
        for (uint32_t word = 0; word < (n + 63) / 64; word += 1)
        {
            for (uint64_t some = heads[word]; some != 0 && left < BUSTER_WF_EMIT_LOOPS; some &= some - 1)
            {
                starts[left] = (word << 6) + (uint32_t)_tzcnt_u64(some);
                left += 1;
            }
        }
        memcpy(order, b2->rpo_order, (size_t)n * sizeof(*order));
        memset(last_of, 0, (size_t)n * sizeof(*last_of));
        // Inner loops first, so that an outer one is turned around finished ones.
        while (left-- > 0)
        {
            const uint32_t start = starts[left];
            const uint32_t h = order[start];
            uint32_t latches = 0;
            const uint32_t end = b2->loop_depth[h] != 0 ? wf_ke_loop_end(fn, b2, h, start, &latches) : start;
            if (end > start)
            {
                const WfOptBlock* const last = &fn->blocks[order[end]];
                const uint32_t next = end + 1 < n ? order[end + 1] : UINT32_MAX;
                bool jumps = false; // the last block goes back to the header, and not by a branch that falls out of the loop
                for (uint32_t s = last->succ_off; s < last->succ_off + last->succ_count && last->succ_count <= 2; s += 1)
                {
                    jumps = jumps || (fn->succs[s] == h && (last->succ_count == 1 || fn->succs[last->succ_off + last->succ_off + 1 - s] != next));
                }
                uint32_t at = jumps && wf_ke_leaves(fn, b2, order, start, end, start) ? start : end;
                // A loop that is left in the middle. Another block that goes back would jump to the middle for nothing.
                for (uint32_t k = end - 1; jumps && at == end && latches == 1 && k > start; k -= 1)
                {
                    at = b2->loop_depth[order[k]] == b2->loop_depth[h] && wf_ke_leaves(fn, b2, order, start, end, k) ? k : at;
                }
                if (at != end)
                {
                    const uint32_t front = at + 1 - start;
                    memcpy(spare, order + start, (size_t)front * sizeof(*order));
                    memmove(order + start, order + at + 1, (size_t)(end - at) * sizeof(*order));
                    memcpy(order + end + 1 - front, spare, (size_t)front * sizeof(*order));
                    last_of[start] = end;
                    turned += 1;
                }
            }
        }
        uint32_t* const code = last_of + n;
        uint32_t at = 0;
        uint8_t* const done = (uint8_t*)spare;
        memset(done, 0, turned != 0 ? n : 0);
        for (uint32_t k = 0; k < n && turned != 0; k += 1)
        {
            const uint32_t place = b2->rpo_num[b2->layout[k]];
            code[at] = order[place];
            if (BUSTER_UNLIKELY(last_of[place] != 0) && done[place] == 0)
            {
                // A turned loop that isn't in another one: all of it.
                const uint32_t count = last_of[place] + 1 - place;
                memcpy(code + at, order + place, (size_t)count * sizeof(*order));
                memset(done + place, 1, count);
                at += count;
            }
            else
            {
                at += done[place] ^ 1;
            }
        }
        turned_order = turned != 0 ? code : b2->layout;
    }
    return turned_order;
}

// ---------------------------------------------------------------------------
// Direct jump-chain threading and redundant jump-to-next elimination (#7057)
// ---------------------------------------------------------------------------

#define BUSTER_WF_KE_JUMP_STACK_WORDS 8
#define BUSTER_WF_KE_JUMP_UNSEEN UINT32_MAX

static inline bool wf_ke_bit(const uint64_t* bits, uint32_t idx)
{
    return ((bits[idx >> 6] >> (idx & 63)) & UINT64_C(1)) != 0;
}

static inline void wf_ke_set_bit(uint64_t* bits, uint32_t idx)
{
    bits[idx >> 6] |= UINT64_C(1) << (idx & 63);
}

static BUSTER_WF_COLD uint32_t wf_ke_skip_nops_cold(const WfOptPhysMop* ops, uint32_t idx)
{
    do
    {
        idx += 1;
    }
    while (ops[idx].op == WF_MOP2_NOP);
    return idx;
}

// Smallest non-NOP op index >= IDX (ops[n].op is a non-NOP sentinel, so no bounds check is needed for idx <= n).
static inline uint32_t wf_ke_skip_nops(const WfOptPhysMop* ops, uint32_t idx)
{
    return BUSTER_LIKELY(ops[idx].op != WF_MOP2_NOP) ? idx : wf_ke_skip_nops_cold(ops, idx);
}

static BUSTER_WF_COLD uint8_t wf_ke_prev_op_cold(const WfOptPhysMop* ops, uint32_t bi)
{
    uint32_t pi = bi;
    while (pi > 0 && ops[pi - 1].op == WF_MOP2_NOP)
    {
        pi -= 1;
    }
    return pi > 0 ? ops[pi - 1].op : WF_MOP2_NOP;
}

static inline void wf_ke_erase_op(WfOptPhysMop* op)
{
    op->op = WF_MOP2_NOP;
    op->cc_scale = 0;
    op->disp = 0;
}

static inline uint32_t wf_ke_next_jmp_lbl(const WfOptPhysMop* ops, const uint32_t* label_op, uint32_t n, uint32_t lc, uint32_t lbl)
{
    uint32_t next = BUSTER_WF_KE_JUMP_UNSEEN;
    if (lbl < lc)
    {
        const uint32_t at = label_op[lbl];
        if (at < n && ops[at].op == WF_MOP2_JMP)
        {
            next = (uint32_t)ops[at].disp;
        }
    }
    return next;
}

// Follow a direct JMP chain starting at START_LBL (known to stand at a WF_MOP2_JMP) with O(1) extra memory using
// Floyd's cycle detection, then compress every intermediate JMP's target in place so subsequent lookups take 1 hop.
static BUSTER_WF_COLD uint32_t wf_ke_resolve_chain_cold(WfOptPhysMop* ops, const uint32_t* label_op, uint32_t n, uint32_t lc,
                                                        uint32_t start_lbl)
{
    const uint32_t next1 = (uint32_t)ops[label_op[start_lbl]].disp;
    uint32_t final_lbl = next1;
    if (next1 != start_lbl && next1 < lc && label_op[next1] < n && ops[label_op[next1]].op == WF_MOP2_JMP)
    {
        uint32_t slow = start_lbl;
        uint32_t fast = next1;
        bool done = false;
        while (!done)
        {
            const uint32_t f1 = wf_ke_next_jmp_lbl(ops, label_op, n, lc, fast);
            if (f1 == BUSTER_WF_KE_JUMP_UNSEEN || f1 == fast)
            {
                final_lbl = fast;
                done = true;
            }
            else
            {
                const uint32_t f2 = wf_ke_next_jmp_lbl(ops, label_op, n, lc, f1);
                if (f2 == BUSTER_WF_KE_JUMP_UNSEEN || f2 == f1)
                {
                    final_lbl = f1;
                    done = true;
                }
                else
                {
                    slow = wf_ke_next_jmp_lbl(ops, label_op, n, lc, slow);
                    fast = f2;
                    if (slow == fast || (slow < lc && fast < lc && label_op[slow] == label_op[fast]))
                    {
                        final_lbl = slow;
                        done = true;
                    }
                }
            }
        }
        uint32_t cur = start_lbl;
        while (cur != final_lbl && cur < lc)
        {
            const uint32_t at = label_op[cur];
            if (at >= n || ops[at].op != WF_MOP2_JMP)
            {
                break;
            }
            const uint32_t nxt = (uint32_t)ops[at].disp;
            ops[at].disp = (int32_t)final_lbl;
            if (nxt == cur || nxt == final_lbl)
            {
                break;
            }
            cur = nxt;
        }
        if (final_lbl < lc && label_op[final_lbl] < n && ops[label_op[final_lbl]].op == WF_MOP2_JMP)
        {
            const uint32_t fat = label_op[final_lbl];
            uint32_t c = (uint32_t)ops[fat].disp;
            ops[fat].disp = (int32_t)final_lbl;
            while (c != final_lbl && c < lc)
            {
                const uint32_t cat = label_op[c];
                if (cat >= n || ops[cat].op != WF_MOP2_JMP)
                {
                    break;
                }
                const uint32_t nxt = (uint32_t)ops[cat].disp;
                ops[cat].disp = (int32_t)final_lbl;
                if (nxt == c || nxt == final_lbl)
                {
                    break;
                }
                c = nxt;
            }
        }
    }
    return final_lbl;
}

// Thread direct jump chains and erase unreachable jump trampolines, jumps to the next live op, and single-jump branch
// inversions by overwriting deleted branches with zero-byte WF_MOP2_NOP (leaving ops[], label_op[], and eh_events[] in place)
// while preserving address-taken labels (block_label / LEA_LABEL), switch tables, edge moves, and .eh_frame events.
static BUSTER_B2_OUTLINE void wf_ke_clean_jumps(WfEmit* e, WfOptIrArena* arena)
{
    _Static_assert(WF_MOP2_JMP_IND + 1 == WF_MOP2_RET && WF_MOP2_JMP_IND + 2 == WF_MOP2_UD2,
                   "non-fallthrough terminators JMP_IND..UD2 must stay contiguous");
    const uint32_t n = e->op_count;
    const uint32_t lc = e->label_count;
    WfOptPhysMop* const ops = e->ops;
    uint32_t* const label_op = e->out->label_op;
    uint32_t* const br = e->br_ops;
    uint32_t bc = e->br_count;
    bool ok = n > 0 && lc > 0 && bc > 0;
    // Fast skip for functions with no unconditional JMPs: only a JCC targeting the very next op can be dropped.
    if (ok && e->jmp_count == 0)
    {
        uint32_t any_next = 0;
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t k = 0; k < bc; k += 1)
        {
            const uint32_t bi = br[k];
            const uint32_t lbl = (uint32_t)ops[bi].disp;
            any_next |= (uint32_t)(lbl < lc && label_op[lbl] == bi + 1);
        }
        ok = any_next != 0;
    }
    const size_t saved_used = arena->used;
    const bool has_pins = (e->fn->flags & BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB) != 0 || e->has_lea_label;
    const uint32_t words = ((n + 63) >> 6) + 1;
    const uint32_t bit_arrays = has_pins ? 2 : 1;
    uint64_t stack_bits[2 * BUSTER_WF_KE_JUMP_STACK_WORDS] __attribute__((aligned(64)));
    uint64_t* bits = stack_bits;
    if (ok && words > BUSTER_WF_KE_JUMP_STACK_WORDS)
    {
        bits = (uint64_t*)wf_opt_ir_arena_alloc(arena, (size_t)words * bit_arrays * sizeof(uint64_t), 64);
        ok = bits != NULL;
    }
    uint64_t* const tgt_bits = bits;
    uint64_t* const pin_bits = has_pins ? bits + words : NULL;
    if (ok && has_pins)
    {
        if (BUSTER_LIKELY(bits == stack_bits))
        {
            memset(pin_bits, 0, BUSTER_WF_KE_JUMP_STACK_WORDS * sizeof(uint64_t));
        }
        else
        {
            memset(pin_bits, 0, (size_t)words * sizeof(uint64_t));
        }
        const bool pin_all = (e->fn->flags & BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB) == 0;
        const uint32_t nb = e->fn->block_count;
        for (uint32_t b = 0; b < nb; b += 1)
        {
            if (pin_all || (e->fn->blocks[b].flags & BUSTER_WF_BB_ADDR_TAKEN) != 0)
            {
                const uint32_t bl = e->block_label[b];
                if (bl < lc && label_op[bl] < n)
                {
                    wf_ke_set_bit(pin_bits, label_op[bl]);
                }
                if (b < lc && label_op[b] < n)
                {
                    wf_ke_set_bit(pin_bits, label_op[b]);
                }
            }
        }
    }
    // ops has +4 slack slots past op_cap; keep a sentinel at ops[n] that is neither JMP nor NOP.
    if (ok)
    {
        ops[n].op = WF_MOP2_UD2;
        ops[n].disp = 0;
    }
    bool has_nops = false;
    bool repeat = ok;
    while (repeat)
    {
        repeat = false;

        // Step 1 + 2 (fused over br[] and switch entries): thread any branch or jump-table entry that lands on a JMP
        // (with in-place chain compression) and mark all post-threading target op indices in tgt_bits.
        if (BUSTER_UNLIKELY(has_pins))
        {
            memcpy(tgt_bits, pin_bits, (size_t)words * sizeof(uint64_t));
        }
        else if (BUSTER_LIKELY(bits == stack_bits))
        {
            memset(tgt_bits, 0, BUSTER_WF_KE_JUMP_STACK_WORDS * sizeof(uint64_t));
        }
        else
        {
            memset(tgt_bits, 0, (size_t)words * sizeof(uint64_t));
        }
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t k = 0; k < bc; k += 1)
        {
            const uint32_t bi = br[k];
            uint32_t lbl = (uint32_t)ops[bi].disp;
            uint32_t raw = lbl < lc ? label_op[lbl] : n;
            uint32_t at = raw < n ? raw : n;
            if (BUSTER_UNLIKELY(ops[at].op == WF_MOP2_JMP))
            {
                lbl = wf_ke_resolve_chain_cold(ops, label_op, n, lc, lbl);
                ops[bi].disp = (int32_t)lbl;
                raw = lbl < lc ? label_op[lbl] : n;
                at = raw < n ? raw : n;
            }
            const uint64_t mark = (uint64_t)((uint32_t)(raw < n) & ((uint32_t)(raw != bi) | (uint32_t)(ops[bi].op != WF_MOP2_JMP)));
            tgt_bits[at >> 6] |= mark << (at & 63);
        }
        if (BUSTER_UNLIKELY(e->out->entry_count != 0))
        {
#pragma clang loop vectorize(disable) unroll(disable)
            for (uint32_t k = 0; k < e->out->entry_count; k += 1)
            {
                uint32_t lbl = e->out->entries[k];
                uint32_t raw = lbl < lc ? label_op[lbl] : n;
                uint32_t at = raw < n ? raw : n;
                if (BUSTER_UNLIKELY(ops[at].op == WF_MOP2_JMP))
                {
                    lbl = wf_ke_resolve_chain_cold(ops, label_op, n, lc, lbl);
                    e->out->entries[k] = lbl;
                    raw = lbl < lc ? label_op[lbl] : n;
                    at = raw < n ? raw : n;
                }
                tgt_bits[at >> 6] |= (uint64_t)(raw < n) << (at & 63);
            }
        }

        // Step 3 + 4 (fused backward scan): erase unreachable JMPs, JMP/JCC to next live op, JCC L before JMP L,
        // and invert JCC L1; JMP L2; L1: -> JCC !cc, L2; L1:.
        bool any_erased = has_nops;
        bool deleted_jcc = false;
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t k = bc; k > 0; k -= 1)
        {
            const uint32_t bi = br[k - 1];
            const uint8_t op = ops[bi].op;
            const bool is_jmp = op == WF_MOP2_JMP;
            if (is_jmp && !wf_ke_bit(tgt_bits, bi) && bi > 0)
            {
                const uint8_t p0 = ops[bi - 1].op;
                const uint8_t prev = BUSTER_LIKELY(!has_nops || p0 != WF_MOP2_NOP) ? p0 : wf_ke_prev_op_cold(ops, bi);
                if (prev == WF_MOP2_JMP || (uint32_t)(prev - WF_MOP2_JMP_IND) <= 2)
                {
                    wf_ke_erase_op(&ops[bi]);
                    any_erased = true;
                    continue;
                }
            }
            const uint32_t next_live = BUSTER_LIKELY(!any_erased) ? bi + 1 : wf_ke_skip_nops(ops, bi + 1);
            const uint32_t lbl = (uint32_t)ops[bi].disp;
            const uint32_t raw_target = lbl < lc ? label_op[lbl] : n;
            const uint32_t eff_target = BUSTER_LIKELY(!any_erased) ? raw_target : wf_ke_skip_nops(ops, raw_target < n ? raw_target : n);
            if (BUSTER_UNLIKELY(next_live < n && eff_target == next_live && (!has_pins || !wf_ke_bit(pin_bits, bi))))
            {
                wf_ke_erase_op(&ops[bi]);
                tgt_bits[next_live >> 6] |= (uint64_t)wf_ke_bit(tgt_bits, bi) << (next_live & 63);
                any_erased = true;
                deleted_jcc = deleted_jcc || !is_jmp;
            }
            else if (BUSTER_UNLIKELY(!is_jmp && ops[next_live].op == WF_MOP2_JMP))
            {
                const uint32_t jmp_lbl = (uint32_t)ops[next_live].disp;
                const uint32_t jmp_raw = jmp_lbl < lc ? label_op[jmp_lbl] : n;
                const uint32_t jmp_eff = BUSTER_LIKELY(!any_erased) ? jmp_raw : wf_ke_skip_nops(ops, jmp_raw < n ? jmp_raw : n);
                if (eff_target == jmp_eff && (!has_pins || !wf_ke_bit(pin_bits, bi)))
                {
                    wf_ke_erase_op(&ops[bi]);
                    tgt_bits[next_live >> 6] |= (uint64_t)wf_ke_bit(tgt_bits, bi) << (next_live & 63);
                    any_erased = true;
                    deleted_jcc = true;
                }
                else if (!wf_ke_bit(tgt_bits, next_live) && jmp_eff != next_live)
                {
                    const uint32_t after_jmp = BUSTER_LIKELY(!any_erased) ? next_live + 1 : wf_ke_skip_nops(ops, next_live + 1);
                    if (after_jmp < n && eff_target == after_jmp)
                    {
                        ops[bi].cc_scale ^= 1;
                        ops[bi].disp = (int32_t)jmp_lbl;
                        wf_ke_erase_op(&ops[next_live]);
                        any_erased = true;
                    }
                }
            }
        }

        if (BUSTER_UNLIKELY(deleted_jcc))
        {
            for (uint32_t l = 0; l < lc; l += 1)
            {
                if (label_op[l] < n)
                {
                    label_op[l] = wf_ke_skip_nops(ops, label_op[l]);
                }
            }
            uint32_t kept = 0;
            uint32_t jmps = 0;
            for (uint32_t k = 0; k < bc; k += 1)
            {
                const uint32_t bi = br[k];
                const uint8_t bop = ops[bi].op;
                if (bop != WF_MOP2_NOP)
                {
                    br[kept] = bi;
                    kept += 1;
                    jmps += (uint32_t)(bop == WF_MOP2_JMP);
                }
            }
            bc = kept;
            e->br_count = kept;
            e->jmp_count = jmps;
            has_nops = true;
            repeat = kept > 0;
        }
    }
    arena->used = saved_used;
}

// Emits FN, which B2 allocated as B2 (without certificates or with them). OUT's buffers come from ARENA. HAS_THREAD_LOCALS
// says that some symbol of the module is a thread-local object's.
static bool wf_opt_emit_func(WfOptIrArena* arena, const WfOptModule* mod, const WfOptFunc* fn, const WfOptB2FuncOut* b2,
                             uint32_t isa, bool has_thread_locals, WfOptEmitOut* out)
{
    WfEmit e;
    memset(&e, 0, offsetof(WfEmit, br_inline));
    memset(out, 0, offsetof(WfOptEmitOut, eh_inline));
    e.br_ops = e.br_inline;
    e.br_cap = BUSTER_WF_KE_BR_INLINE;
    e.arena = arena;
    e.mod = mod;
    e.fn = fn;
    e.b2 = b2;
    e.out = out;
    e.isa = isa;
    e.eh_cap = BUSTER_WF_EMIT_EH_INLINE;
    out->eh_events = out->eh_inline;
    e.callee = BUSTER_WF_EMIT_NONE;
    e.stack_align = 16u;
    e.check_each = b2->wide_bytes != 0u || b2->has_masks;
    e.free_vector = (wf_ir_type_isa(WF_IR_TY_V512) & ~fn->isa) == 0u ? BUSTER_WF_B2_XMM_HIGH_BASE : BUSTER_WF_B2_XMM_BASE + 15u;
    e.callee_mask = b2->callee_saved_mask;
    e.refused = fn->param_count > BUSTER_WF_IR_MAX_ARGS ? "too many parameters"
                : b2->has_overaligned_local ? "a local aligned to more than 16 bytes" : NULL;
    // What the buffers must hold: every op, the expansions, the edges' moves twice (inline and in a stub never both, but
    // a duplicate edge may count for two), and the switches' searches and tables.
    const WfEmitNeeds needs = wf_ke_needs(b2->pmops, b2->pmop_count);
    const uint32_t expansions = needs.expansions;
    uint32_t entries = 0u;
    uint32_t tables = 0u;
    // Static label addresses need no switch table. Skip the walk when even
    // all the cases in the function together could not fill one.
    const uint32_t table_blocks = fn->switch_case_count >= BUSTER_WF_EMIT_TABLE_CASES ? b2->rpo_count : 0u;
    for (uint32_t ri = 0u; ri < table_blocks; ri += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[b2->layout[ri]];
        const uint32_t term = blk->inst_off + blk->inst_count - 1u;
        const bool big = fn->insts[term].op == WF_IR_OP_BR_TABLE && wf_ir_aux_hi(fn->aux[term].imm_u64) >= BUSTER_WF_EMIT_TABLE_CASES;
        entries += big ? BUSTER_WF_EMIT_TABLE_MOST : 0u;
        tables += big ? 1u : 0u;
    }
    const uint64_t op_cap = 64u + (uint64_t)b2->pmop_count + (uint64_t)expansions * 24u + (uint64_t)b2->edge_mop_count * 5u +
                            (uint64_t)fn->succ_count * 2u + (uint64_t)fn->switch_case_count * 8u + entries / 2u + BUSTER_WF_EMIT_EXPANSION;
    const uint64_t label_cap = 16u + (uint64_t)fn->block_count + (uint64_t)fn->succ_count + (uint64_t)expansions * 2u +
                               (uint64_t)fn->switch_case_count;
    const uint32_t const_cap = (4u + expansions + b2->edge_mop_count) * (b2->wide_bytes != 0u ? 4u : 1u);
    if (e.refused == NULL && op_cap < (UINT32_C(1) << 26))
    {
        e.op_cap = (uint32_t)op_cap;
        e.label_cap = (uint32_t)label_cap;
        e.const_cap = const_cap;
        e.ops = (WfOptPhysMop*)wf_opt_ir_arena_alloc(arena, (size_t)(op_cap + 4u) * sizeof(WfOptPhysMop), 64u);
        e.stubs = (WfEmitStub*)wf_opt_ir_arena_alloc(arena, ((size_t)fn->succ_count + 1u) * sizeof(WfEmitStub), 64u);
        e.block_label = (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)fn->block_count + 1u) * sizeof(uint32_t), 64u);
        out->label_op = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)label_cap * sizeof(uint32_t), 64u);
        out->consts = (WfOptConst128*)wf_opt_ir_arena_alloc(arena, (size_t)const_cap * sizeof(WfOptConst128), 64u);
        out->tables = (WfOptEmitTable*)wf_opt_ir_arena_alloc(arena, ((size_t)tables + 1u) * sizeof(WfOptEmitTable), 64u);
        out->entries = (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)entries + 1u) * sizeof(uint32_t), 64u);
        if (e.ops == NULL || e.stubs == NULL || e.block_label == NULL || out->label_op == NULL || out->consts == NULL ||
            out->tables == NULL || out->entries == NULL)
        {
            e.refused = "no memory to emit it";
        }
    }
    else if (e.refused == NULL)
    {
        e.refused = "it is too large";
    }
    if (e.refused == NULL)
    {
        e.label_count = fn->block_count;
        // Every reachable block gets a position in wf_ke_block. Keep zero for unreachable blocks.
        if (b2->rpo_count < fn->block_count)
        {
            memset(out->label_op, 0, (size_t)fn->block_count * sizeof(uint32_t));
        }
        e.pushes = wf_b2_pushes(e.callee_mask);
        e.bias = (int32_t)((8u * e.pushes + 15u) & ~15u);
        e.hidden = (fn->flags & BUSTER_WF_IR_FN_RETURNS_IN_MEMORY) != 0u;
        e.variadic = needs.va_starts;
        e.scratch = (uint32_t)e.bias + ((b2->frame_bytes + 15u) & ~15u) + 32u;
        e.hidden_at = e.scratch + (e.hidden ? 16u : 0u);
        e.save = e.hidden_at + (needs.va_starts ? 176u : 0u);
        e.pairs = e.save + (needs.pairs ? 16u * fn->param_count : 0u);
        e.frame = e.pairs;
        e.outgoing = (needs.outgoing + 15u) & ~15u;
        if ((uint64_t)e.frame + e.outgoing >= BUSTER_WF_B2_FRAME_MOST)
        {
            wf_ke_refuse(&e, "a frame of 2^31 bytes or more");
        }
        // A call's descriptors are in the function's pool of constants, which few functions have.
        for (uint32_t i = 0u; i < fn->inst_count && fn->const_pool_count != 0u; i += 1u)
        {
            if (fn->insts[i].op == WF_IR_OP_CALL || fn->insts[i].op == WF_IR_OP_CALL_IND)
            {
                wf_ke_call_needs(&e, i);
            }
        }
        // No other function has an op on more than 16 bytes.
        if (BUSTER_UNLIKELY((fn->isa & BUSTER_WF_ISA_AVX) != 0u))
        {
            wf_ke_wide_needs(&e);
        }
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            e.block_label[b] = b;
        }
        // A computed goto cannot make an edge's moves before it jumps, so a block's address is that edge's stub.
        const uint32_t jump_blocks = fn->ind_target_count != 0u && b2->edge_mop_count != 0u ? b2->rpo_count : 0u;
        for (uint32_t ri = 0u; ri < jump_blocks; ri += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b2->layout[ri]];
            const bool jumps = fn->insts[blk->inst_off + blk->inst_count - 1u].op == WF_IR_OP_INDIRECT_BR;
            for (uint32_t s = blk->succ_off; jumps && s < blk->succ_off + blk->succ_count; s += 1u)
            {
                e.block_label[fn->succs[s]] = wf_ke_edge_label(&e, s);
            }
        }
        const uint32_t entry = b2->rpo_order[0];
        const WfOptPhysMop* const params = b2->pmops + b2->bb_pmop_off[entry];
        wf_ke_places(&e);
        e.dirty = e.dirty || e.places.wide;
        wf_ke_prologue(&e);
        const uint32_t param_ops = wf_ke_param_ops(params, b2->bb_pmop_cnt[entry]);
        wf_ke_params(&e, params, param_ops, &e.places);
        e.cur_bb = UINT32_MAX;
        const uint32_t* const order = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u ? b2->layout : wf_ke_turned(arena, fn, b2);
        for (uint32_t ri = 0u; ri < b2->rpo_count && e.refused == NULL; ri += 1u)
        {
            e.next_label = ri + 1u < b2->rpo_count ? order[ri + 1u] : UINT32_MAX;
            const uint32_t b = order[ri];
            wf_ke_block(&e, arena, b, b == entry ? param_ops : 0u);
        }
        e.next_label = UINT32_MAX;
        for (uint32_t s = 0u; s < e.stub_count && e.refused == NULL; s += 1u)
        {
            wf_ke_place(&e, e.stubs[s].label);
            wf_ke_edge_moves(&e, e.stubs[s].edge);
            wf_ke_jmp(&e, fn->succs[e.stubs[s].edge]);
        }
        if (e.br_count != 0 && !e.br_overflow && e.refused == NULL)
        {
            wf_ke_clean_jumps(&e, arena);
        }
        if (has_thread_locals && e.refused == NULL)
        {
            wf_ke_thread_locals(&e, arena);
        }
        if (e.refused == NULL)
        {
            uint32_t last_op = e.op_count;
            while (last_op > 0 && e.ops[last_op - 1].op == WF_MOP2_NOP)
            {
                last_op -= 1;
            }
            out->no_end_ret = last_op == 0 || e.ops[last_op - 1].op != WF_MOP2_RET;
            // Ordinary single-trailing-`leave; ret` function with no borrows needs no per-instruction EH events.
            if (!out->no_end_ret && out->eh_event_count == 1u && out->eh_events[0].kind == WF_EMIT_EH_RET &&
                out->eh_events[0].op_idx + 1 == last_op)
            {
                out->eh_event_count = 0u;
            }
        }
    }
    out->ops = e.ops;
    out->op_count = e.op_count;
    out->block_label = e.block_label;
    out->label_count = e.label_count;
    out->refused = e.refused;
    return e.refused == NULL;
}

// Final addresses of the current function only. A computed goto on a
// critical edge enters its move stub. The address in data and BLOCKADDR
// in code must name exactly the same instruction.
typedef struct WfOptBlockSites WfOptBlockSites;
struct WfOptBlockSites
{
    const WfOptFunc* fn;
    const WfOptB2FuncOut* b2;
    const WfOptEmitOut* emit;
    const uint32_t* label_off;
    uint32_t start;
};

static bool wf_opt_emit_block_address(const WfOptBlockSites* sites, const WfOptGlobalReloc* r, uint32_t* addr)
{
    const uint32_t bb = wf_ir_aux_hi((uint64_t)r->addend);
    const bool ok = sites != NULL && wf_ir_aux_lo((uint64_t)r->addend) == sites->fn->sym_id &&
                    bb < sites->fn->block_count && sites->b2->rpo_num[bb] != UINT32_MAX;
    if (ok)
    {
        *addr = sites->start + sites->label_off[sites->emit->block_label[bb]];
    }
    return ok;
}

// Writes the jump tables into the encoded function at TEXT, whose labels lie at LABEL_OFF.
static void wf_opt_emit_tables(const WfOptEmitOut* out, const uint32_t* label_off, uint8_t* text)
{
    for (uint32_t t = 0u; t < out->table_count; t += 1u)
    {
        const WfOptEmitTable* const table = &out->tables[t];
        const uint32_t start = label_off[table->label];
        for (uint32_t k = 0u; k < table->entry_count; k += 1u)
        {
            const int32_t distance = (int32_t)(label_off[out->entries[table->entry_first + k]] - start);
            memcpy(text + start + (size_t)k * 4u, &distance, 4u);
        }
    }
}
