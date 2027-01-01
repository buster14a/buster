// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_opt_b2_test --dump-enc (#5525): B2's allocated functions as the final instruction stream an encoder reads, a WFENC1
// file (tests/compiler/opt/corpus.h). WFMOP1 is the register allocator's output, not code: it has no block-to-edge map,
// prologue, layout, parameter types or symbol for a folded RIP-relative load. All of that is at hand here, so this adds
// it:
//   - blocks in reverse postorder, jumps to the next block dropped, each edge's moves in its only predecessor's or
//     successor's block or, on a critical edge, in a stub after the function;
//   - pushes, frame, epilogues, incoming parameters from their SysV places;
//   - each machine op as its one instruction, or few: divisions with their sign extension, a switch as a range check and
//     a table, or compares when sparse, and what no encoder decides (copies of aggregates, varargs, __int128 arithmetic) as
//     calls to helpers.
// The result has the shape, sizes, registers and branch distances of B2's code. It is encoded and decoded, never run:
// argument moves keep B2's order, which is not a parallel copy, and inline asm, whose text the IR does not keep, is gone.
// tests/compiler/opt/b2.c includes it after compiler/opt/b2_verify.c.
#pragma once

#include "corpus.h"

typedef struct WfFinStub WfFinStub;
struct WfFinStub
{
    uint32_t label;
    uint32_t edge;
    uint32_t target_label;
};

typedef struct WfFin WfFin;
struct WfFin
{
    const WfOptModule* mod;
    const WfOptFunc* fn;
    const WfOptB2FuncOut* out;
    WfCorpusVec insns;
    WfCorpusVec funcs;
    WfCorpusVec tables;
    WfCorpusVec entries;
    WfCorpusVec syms;
    WfCorpusVec str;
    WfCorpusVec stubs;
    uint32_t helper_sym;  // the first of wf_fin_helpers' symbols
    uint32_t label_base;  // block B of the function is label label_base + B
    uint32_t label_count; // of the unit so far
    uint32_t fconst_count;
    uint32_t edge_mops;   // written for the function so far
    uint16_t callee_mask; // the function's pushes
    char error[160];
};

enum WfFinHelper
{
    WF_FIN_MEMCPY,
    WF_FIN_MEMMOVE,
    WF_FIN_MEMSET,
    WF_FIN_VA_START,
    WF_FIN_VA_ARG,
    WF_FIN_VA_COPY,
    WF_FIN_I128,   // __int128 arithmetic, which B2 leaves as one op on a vector register
    WF_FIN_X86,    // an instruction with fixed registers, which takes several around it
    WF_FIN_FCONST, // the unit's floating-point constants, 16 bytes each
    WF_FIN_HELPER_COUNT,
};

static const char* const wf_fin_helpers[WF_FIN_HELPER_COUNT] = {
    "memcpy", "memmove", "memset", "wf_va_start", "wf_va_arg", "wf_va_copy", "wf_i128", "wf_x86", "wf_fconst",
};

static void wf_fin_fail(WfFin* f, const char* what, uint32_t op)
{
    if (f->error[0] == '\0')
    {
        const WfOptSymbol* const sym = &f->mod->syms[f->fn->sym_id];
        snprintf(f->error, sizeof(f->error), "%.*s: %s (machine op %u)", (int)sym->name_len, f->mod->str_pool + sym->name_off,
                 what, op);
    }
}

static void wf_fin_sym(WfFin* f, const char* name, uint32_t len, bool is_global)
{
    WfCorpusEncSym* const s = (WfCorpusEncSym*)wf_corpus_vec_add(&f->syms, 1u, sizeof(*s));
    char* const dst = (char*)wf_corpus_vec_add(&f->str, len, 1u);
    if (s != NULL && dst != NULL)
    {
        *s = (WfCorpusEncSym){ .name_off = f->str.count - len, .name_len = len, .is_global = is_global ? 1u : 0u };
        memcpy(dst, name, len);
    }
}

static void wf_fin_begin(WfFin* f, const WfOptModule* mod)
{
    memset(f, 0, sizeof(*f));
    f->mod = mod;
    for (uint32_t i = 0u; i < mod->sym_count; i += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[i];
        if (s->kind == WF_IR_SYM_FUNC_DEF || s->kind == WF_IR_SYM_FUNC_EXTERN)
        {
            wf_fin_sym(f, mod->str_pool + s->name_off, s->name_len, (s->flags & BUSTER_WF_IR_SYM_STATIC) == 0u);
        }
        else
        {
            // Block-scope statics share names, and a stream needs none of them.
            char name[16];
            wf_fin_sym(f, name, (uint32_t)snprintf(name, sizeof(name), "d%u", i), true);
        }
    }
    f->helper_sym = mod->sym_count;
    for (uint32_t i = 0u; i < WF_FIN_HELPER_COUNT; i += 1u)
    {
        wf_fin_sym(f, wf_fin_helpers[i], (uint32_t)strlen(wf_fin_helpers[i]), true);
    }
}

// ---------------------------------------------------------------------------
// One instruction
// ---------------------------------------------------------------------------

static WfCorpusEncInsn* wf_fin_put(WfFin* f, uint8_t op, uint8_t width, uint8_t reg, uint8_t rm)
{
    static WfCorpusEncInsn lost;
    WfCorpusEncInsn* in = (WfCorpusEncInsn*)wf_corpus_vec_add(&f->insns, 1u, sizeof(*in));
    in = in != NULL ? in : &lost;
    *in = (WfCorpusEncInsn){
        .op = op,
        .width = width,
        .reg = reg,
        .rm = rm,
        .index = BUSTER_WF_CORPUS_REG_NONE,
        .vvvv = BUSTER_WF_CORPUS_REG_NONE,
    };
    return in;
}

static void wf_fin_put_imm(WfFin* f, uint8_t op, uint8_t width, uint8_t rm, int32_t imm)
{
    WfCorpusEncInsn* const in = wf_fin_put(f, op, width, BUSTER_WF_CORPUS_REG_NONE, rm);
    in->flags = BUSTER_WF_CORPUS_ENC_F_IMM;
    in->imm = imm;
}

static void wf_fin_put_label(WfFin* f, uint8_t op, uint32_t label, uint8_t cc)
{
    WfCorpusEncInsn* const in = wf_fin_put(f, op, 0u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_CORPUS_REG_NONE);
    in->imm = (int32_t)label;
    in->cc_scale = cc;
}

static void wf_fin_put_call(WfFin* f, uint32_t sym)
{
    wf_fin_put(f, WF_ENC_CALL, 0u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_CORPUS_REG_NONE)->imm = (int32_t)sym;
}

// Makes IN's rm the memory operand of PM: a frame slot, SYM + disp, or disp(BASE, INDEX, scale).
static void wf_fin_mem(WfFin* f, WfCorpusEncInsn* in, const WfOptPhysMop* pm, uint8_t base, uint8_t index, uint32_t sym)
{
    in->flags |= BUSTER_WF_CORPUS_ENC_F_MEM;
    in->disp = pm->disp;
    in->rm = base;
    if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
    {
        in->rm = BUSTER_WF_B2_GPR_RBP;
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
    {
        in->flags |= BUSTER_WF_CORPUS_ENC_F_RIP;
        in->rm = BUSTER_WF_CORPUS_REG_NONE;
        if (sym >= f->mod->sym_count || (in->flags & BUSTER_WF_CORPUS_ENC_F_IMM) != 0u)
        {
            wf_fin_fail(f, "a RIP-relative operand has no symbol", pm->op);
        }
        in->imm = (int32_t)sym;
    }
    else
    {
        in->index = index;
        in->cc_scale |= (uint8_t)(wf_b2_unpack_scale(pm->cc_scale) << 4);
        if (base >= 16u)
        {
            wf_fin_fail(f, "a memory operand has no base register", pm->op);
        }
    }
}

// The move that loads, stores or copies a WIDTH-byte value in a register of REG's class.
static uint8_t wf_fin_mov_op(uint8_t reg, uint8_t width)
{
    return reg < BUSTER_WF_B2_XMM_BASE ? (uint8_t)WF_ENC_MOV : (uint8_t)(width <= 8u ? WF_ENC_VMOVS : WF_ENC_VMOVUPS);
}

static uint8_t wf_fin_lane(uint8_t reg)
{
    return reg == BUSTER_WF_B2_REG_NONE ? BUSTER_WF_CORPUS_REG_NONE : wf_b2_reg_lane(reg);
}

static uint8_t wf_fin_w32(uint8_t width)
{
    return width == 8u ? 8u : 4u;
}

static void wf_fin_copy(WfFin* f, uint8_t dst, uint8_t src, uint8_t width)
{
    if (dst < BUSTER_WF_B2_XMM_BASE && src < BUSTER_WF_B2_XMM_BASE)
    {
        if (dst != src)
        {
            (void)wf_fin_put(f, WF_ENC_MOV, wf_fin_w32(width), dst, src);
        }
    }
    else if (dst >= BUSTER_WF_B2_KMASK_BASE || src >= BUSTER_WF_B2_KMASK_BASE)
    {
        wf_fin_fail(f, "a copy has no register, or a mask register", WF_MOP2_MOV_RR);
    }
    else if (dst >= BUSTER_WF_B2_XMM_BASE && src >= BUSTER_WF_B2_XMM_BASE)
    {
        if (dst != src)
        {
            (void)wf_fin_put(f, WF_ENC_VMOVAPS, 16u, wf_fin_lane(dst), wf_fin_lane(src));
        }
    }
    else
    {
        const bool to_gpr = dst < BUSTER_WF_B2_XMM_BASE;
        WfCorpusEncInsn* const in = wf_fin_put(f, width == 8u ? WF_ENC_VMOVQ : WF_ENC_VMOVD, 16u,
                                               wf_fin_lane(to_gpr ? src : dst), wf_fin_lane(to_gpr ? dst : src));
        in->flags = to_gpr ? BUSTER_WF_CORPUS_ENC_F_STORE : 0u;
    }
}

// Loads WIDTH bytes at PM's address into DST: subwords zero-extend, as compilers load them.
static void wf_fin_load(WfFin* f, const WfOptPhysMop* pm, uint8_t dst, uint8_t width, uint8_t base, uint8_t index, uint32_t sym)
{
    const bool gpr = dst < BUSTER_WF_B2_XMM_BASE;
    const uint8_t op = gpr && width == 1u   ? (uint8_t)WF_ENC_MOVZX8
                       : gpr && width == 2u ? (uint8_t)WF_ENC_MOVZX16
                                            : wf_fin_mov_op(dst, width);
    wf_fin_mem(f, wf_fin_put(f, op, gpr ? wf_fin_w32(width) : width, wf_fin_lane(dst), 0u), pm, base, index, sym);
}

static void wf_fin_store(WfFin* f, const WfOptPhysMop* pm, uint8_t src, uint8_t width, uint8_t base, uint8_t index, uint32_t sym)
{
    WfCorpusEncInsn* const in = wf_fin_put(f, wf_fin_mov_op(src, width), width, wf_fin_lane(src), 0u);
    in->flags = BUSTER_WF_CORPUS_ENC_F_STORE;
    wf_fin_mem(f, in, pm, base, index, sym);
}

// ---------------------------------------------------------------------------
// Machine ops
// ---------------------------------------------------------------------------

static uint8_t wf_fin_val_ty(const WfOptFunc* fn, uint32_t val)
{
    return val < fn->inst_count                  ? fn->insts[val].ty
           : val - fn->inst_count < fn->home_count ? fn->home_tys[val - fn->inst_count]
                                                   : (uint8_t)WF_IR_TY_VOID;
}

// Machine ops that are one instruction reg <- [vvvv op] rm, with a memory form of the same shape.
typedef struct WfFinAlu WfFinAlu;
struct WfFinAlu
{
    uint8_t op;    // 0 when the machine op is not one of these
    uint8_t shape; // 1: rm <- rm op reg; 2: reg <- reg op rm; 3: reg <- vvvv op rm; 4: compares src0 with rm
};

static const WfFinAlu wf_fin_alu[WF_MOP2_OP_COUNT] = {
    [WF_MOP2_ADD_RR] = { WF_ENC_ADD, 1u },     [WF_MOP2_ADD_RI] = { WF_ENC_ADD, 1u },
    [WF_MOP2_ADD_RM] = { WF_ENC_ADD, 2u },     [WF_MOP2_SUB_RR] = { WF_ENC_SUB, 1u },
    [WF_MOP2_SUB_RI] = { WF_ENC_SUB, 1u },     [WF_MOP2_SUB_RM] = { WF_ENC_SUB, 2u },
    [WF_MOP2_AND_RR] = { WF_ENC_AND, 1u },     [WF_MOP2_AND_RI] = { WF_ENC_AND, 1u },
    [WF_MOP2_AND_RM] = { WF_ENC_AND, 2u },     [WF_MOP2_OR_RR] = { WF_ENC_OR, 1u },
    [WF_MOP2_OR_RI] = { WF_ENC_OR, 1u },       [WF_MOP2_OR_RM] = { WF_ENC_OR, 2u },
    [WF_MOP2_XOR_RR] = { WF_ENC_XOR, 1u },     [WF_MOP2_XOR_RI] = { WF_ENC_XOR, 1u },
    [WF_MOP2_XOR_RM] = { WF_ENC_XOR, 2u },     [WF_MOP2_MUL_RR] = { WF_ENC_IMUL, 2u },
    [WF_MOP2_MUL_RM] = { WF_ENC_IMUL, 2u },    [WF_MOP2_SHL_RI] = { WF_ENC_SHL, 1u },
    [WF_MOP2_SHR_RI] = { WF_ENC_SHR, 1u },     [WF_MOP2_SAR_RI] = { WF_ENC_SAR, 1u },
    [WF_MOP2_CMOVCC] = { WF_ENC_CMOVCC, 2u },  [WF_MOP2_CMP_RR] = { WF_ENC_CMP, 4u },
    [WF_MOP2_CMP_RI] = { WF_ENC_CMP, 4u },     [WF_MOP2_CMP_RM] = { WF_ENC_CMP, 4u },
    [WF_MOP2_TEST_RR] = { WF_ENC_TEST, 4u },   [WF_MOP2_TEST_RI] = { WF_ENC_TEST, 4u },
    [WF_MOP2_UCOMIS_RR] = { WF_ENC_VUCOMIS, 4u }, [WF_MOP2_UCOMIS_RM] = { WF_ENC_VUCOMIS, 4u },
    [WF_MOP2_FADD_RR] = { WF_ENC_VADD, 3u },   [WF_MOP2_FADD_RM] = { WF_ENC_VADD, 3u },
    [WF_MOP2_FSUB_RR] = { WF_ENC_VSUB, 3u },   [WF_MOP2_FSUB_RM] = { WF_ENC_VSUB, 3u },
    [WF_MOP2_FMUL_RR] = { WF_ENC_VMUL, 3u },   [WF_MOP2_FMUL_RM] = { WF_ENC_VMUL, 3u },
    [WF_MOP2_FDIV_RR] = { WF_ENC_VDIV, 3u },   [WF_MOP2_FDIV_RM] = { WF_ENC_VDIV, 3u },
};

// The condition of ordered equality and its inverse without their test for a NaN, any other as it is.
static uint8_t wf_fin_cc(uint8_t cc)
{
    return cc == BUSTER_WF_B2_CC_OEQ ? 4u : cc == BUSTER_WF_B2_CC_UNE ? 5u : cc;
}

static void wf_fin_alu_op(WfFin* f, const WfOptPhysMop* pm)
{
    const WfFinAlu alu = wf_fin_alu[pm->op];
    const bool mem = (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
    const bool imm = (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
    const bool fp = alu.op == WF_ENC_VUCOMIS || alu.shape == 3u;
    // Arithmetic on a subword is done on 32 bits; a compare reads the subword alone.
    const uint8_t width = fp || alu.shape == 4u ? pm->width : wf_fin_w32(pm->width);
    const uint8_t s0 = wf_fin_lane(pm->src0_reg);
    const uint8_t s1 = wf_fin_lane(pm->src1_reg);
    const uint8_t dst = wf_fin_lane(pm->dst_reg);
    if (fp && pm->width != 4u && pm->width != 8u)
    {
        wf_fin_fail(f, "long double arithmetic", pm->op);
    }
    if (alu.shape < 3u)
    {
        wf_fin_copy(f, pm->dst_reg, pm->src0_reg, pm->width);
    }
    WfCorpusEncInsn* in;
    if (imm)
    {
        in = wf_fin_put(f, alu.op, width, BUSTER_WF_CORPUS_REG_NONE, alu.shape == 4u ? s0 : dst);
        in->flags = BUSTER_WF_CORPUS_ENC_F_IMM;
        in->imm = pm->disp;
    }
    else if (mem || alu.shape == 2u || alu.shape == 3u || fp)
    {
        in = wf_fin_put(f, alu.op, width, alu.shape == 4u ? s0 : dst, s1);
    }
    else
    {
        in = wf_fin_put(f, alu.op, width, s1, alu.shape == 4u ? s0 : dst);
        in->flags = BUSTER_WF_CORPUS_ENC_F_STORE;
    }
    in->vvvv = alu.shape == 3u ? s0 : in->vvvv;
    in->cc_scale = alu.op == WF_ENC_CMOVCC ? wf_fin_cc(wf_b2_unpack_cc(pm->cc_scale)) : 0u;
    if (mem)
    {
        const bool rip = (pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u;
        wf_fin_mem(f, in, pm, s1, wf_fin_lane(pm->idx_reg),
                   rip ? (uint32_t)pm->imm32 : BUSTER_WF_IR_SYM_NONE);
    }
}

// An extension or conversion: reg <- rm, or reg <- vvvv, rm for the scalar conversions, which keep reg's upper half.
static void wf_fin_convert(WfFin* f, const WfOptPhysMop* pm, uint8_t op, uint8_t width, bool merges)
{
    WfCorpusEncInsn* const in = wf_fin_put(f, op, width, wf_fin_lane(pm->dst_reg), wf_fin_lane(pm->src0_reg));
    in->vvvv = merges ? in->reg : in->vvvv;
    if ((pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u)
    {
        const bool rip = (pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u;
        wf_fin_mem(f, in, pm, wf_fin_lane(pm->src0_reg), wf_fin_lane(pm->src1_reg),
                   rip ? (uint32_t)pm->imm32 : BUSTER_WF_IR_SYM_NONE);
    }
}

static void wf_fin_fconst(WfFin* f, WfCorpusEncInsn* in);

static void wf_fin_block_address(WfFin* f, uint8_t dst, uint32_t block)
{
    WfCorpusEncInsn* const in = wf_fin_put(f, WF_ENC_LEA, 8u, dst, 0u);
    in->flags = BUSTER_WF_CORPUS_ENC_F_MEM | BUSTER_WF_CORPUS_ENC_F_RIP | BUSTER_WF_CORPUS_ENC_F_LABEL;
    in->rm = BUSTER_WF_CORPUS_REG_NONE;
    in->imm = (int32_t)(f->label_base + block);
}

// A register argument where it stands in the list; K-Emit moves them all together.
static void wf_fin_arg(WfFin* f, const WfOptPhysMop* pm)
{
    const uint8_t to = pm->cc_scale & 31u;
    const uint8_t w = pm->width;
    const uint32_t none = BUSTER_WF_CORPUS_REG_NONE;
    const bool memory = (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
    if (pm->src0_reg != BUSTER_WF_B2_REG_NONE)
    {
        WfOptPhysMop at = { .op = pm->op, .disp = pm->disp };
        if (pm->imm32 == BUSTER_WF_B2_ARG_AT)
        {
            wf_fin_load(f, &at, to, w, pm->src0_reg, (uint8_t)none, 0u);
        }
        else
        {
            wf_fin_copy(f, to, pm->src0_reg, w);
        }
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
    {
        if (memory)
        {
            wf_fin_mem(f, wf_fin_put(f, WF_ENC_LEA, 8u, to, 0u), pm, 0u, 0u, (uint32_t)pm->imm32);
        }
        else
        {
            wf_fin_block_address(f, to, (uint32_t)pm->imm32);
        }
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
    {
        const bool part = memory && (pm->imm32 & 0xFF) == BUSTER_WF_B2_ARG_AT;
        if (memory)
        {
            wf_fin_load(f, pm, part ? (uint8_t)BUSTER_WF_B2_GPR_RAX : to, part ? 8u : w, 0u, 0u, 0u);
        }
        else
        {
            wf_fin_mem(f, wf_fin_put(f, WF_ENC_LEA, 8u, to, 0u), pm, 0u, 0u, BUSTER_WF_IR_SYM_NONE);
        }
        if (part)
        {
            WfOptPhysMop at = { .op = pm->op, .disp = pm->imm32 >> 8 };
            wf_fin_load(f, &at, to, w, BUSTER_WF_B2_GPR_RAX, (uint8_t)none, 0u);
        }
    }
    else if (to >= BUSTER_WF_B2_XMM_BASE)
    {
        wf_fin_fconst(f, wf_fin_put(f, wf_fin_mov_op(to, w), w, wf_fin_lane(to), 0u));
    }
    else
    {
        WfCorpusEncInsn* const in = wf_fin_put(f, w == 8u ? WF_ENC_MOVABS : WF_ENC_MOV, w == 8u ? 8u : 4u, (uint8_t)none, to);
        in->flags = BUSTER_WF_CORPUS_ENC_F_IMM;
        in->disp = w == 8u ? pm->disp : 0;
        in->imm = w == 8u ? pm->imm32 : pm->disp;
    }
}

// A copy or a fill of a few bytes: 16, 8, 4, 2 and 1 at a time.
static void wf_fin_pieces(WfFin* f, const WfOptPhysMop* pm, bool fill)
{
    const bool frame = (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    const bool source = !fill && wf_b2_copy_frame_bytes(pm->cc_scale) != 0u;
    const bool outgoing = !fill && (pm->cc_scale & BUSTER_WF_B2_OUTGOING) != 0u;
    const uint8_t to = outgoing ? (uint8_t)BUSTER_WF_B2_GPR_RSP : pm->src0_reg;
    const uint32_t byte = frame ? pm->cc_scale : (uint8_t)pm->disp;
    const uint32_t count = source ? wf_b2_copy_frame_bytes(pm->cc_scale) : (uint32_t)pm->imm32;
    uint32_t piece = fill ? (byte == 0u || byte == 255u ? 8u : 4u) : pm->dst_reg >= BUSTER_WF_B2_XMM_BASE ? 16u : 8u;
    for (uint32_t at = 0u; at < count; at += piece)
    {
        const uint32_t left = count - at;
        while (piece > left)
        {
            piece /= 2u;
        }
        const uint8_t through = piece < 4u && pm->dst_reg >= BUSTER_WF_B2_XMM_BASE ? (uint8_t)BUSTER_WF_B2_GPR_RAX : pm->dst_reg;
        WfOptPhysMop dst = { .op = pm->op, .flags = frame ? BUSTER_WF_PMOP_F_MEM_FRAME : 0u };
        WfOptPhysMop src = { .op = pm->op, .flags = source ? BUSTER_WF_PMOP_F_MEM_FRAME : 0u };
        src.disp = (source ? pm->imm32 : 0) + (int32_t)at;
        dst.disp = (frame || outgoing ? pm->disp : 0) + (int32_t)at;
        if (fill)
        {
            WfCorpusEncInsn* const in = wf_fin_put(f, WF_ENC_MOV, (uint8_t)piece, BUSTER_WF_CORPUS_REG_NONE, 0u);
            in->flags = BUSTER_WF_CORPUS_ENC_F_IMM;
            in->imm = (int32_t)(byte * (piece == 1u ? 1u : piece == 2u ? 0x101u : 0x1010101u));
            in->imm = piece == 1u ? (int8_t)in->imm : piece == 2u ? (int16_t)in->imm : in->imm;
            wf_fin_mem(f, in, &dst, to, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_IR_SYM_NONE);
        }
        else
        {
            wf_fin_load(f, &src, through, (uint8_t)piece, pm->src1_reg, BUSTER_WF_CORPUS_REG_NONE, 0u);
            wf_fin_store(f, &dst, through, (uint8_t)piece, to, BUSTER_WF_CORPUS_REG_NONE, 0u);
        }
    }
}

// An operand in the unit's constant pool.
static void wf_fin_fconst(WfFin* f, WfCorpusEncInsn* in)
{
    in->flags |= BUSTER_WF_CORPUS_ENC_F_MEM | BUSTER_WF_CORPUS_ENC_F_RIP;
    in->rm = BUSTER_WF_CORPUS_REG_NONE;
    in->imm = (int32_t)(f->helper_sym + WF_FIN_FCONST);
    in->disp = (int32_t)(f->fconst_count * 16u);
    f->fconst_count += 1u;
}

// Parameter K's SysV place, moved to PM's register, or to its slot when the allocator spilled it. An aggregate counts as
// one integer here.
static void wf_fin_param(WfFin* f, const WfOptPhysMop* pm)
{
    const WfOptFunc* const fn = f->fn;
    const uint32_t k = (uint32_t)pm->imm32;
    uint32_t gprs = 0u;
    uint32_t xmms = 0u;
    uint32_t stack = 0u;
    uint8_t from = BUSTER_WF_B2_REG_NONE;
    if (k >= fn->param_count || fn->param_off + fn->param_count > f->mod->param_used)
    {
        wf_fin_fail(f, "a parameter has no type", pm->op);
    }
    for (uint32_t i = 0u; i <= k && f->error[0] == '\0'; i += 1u)
    {
        const bool xmm = wf_b2_type_rclass(f->mod->param_tys[fn->param_off + i]) == WF_B2_RC_XMM;
        from = xmm && xmms < 8u    ? (uint8_t)(BUSTER_WF_B2_XMM_BASE + xmms)
               : !xmm && gprs < 6u ? wf_b2_sysv_gpr_args[gprs]
                                   : BUSTER_WF_B2_REG_NONE;
        xmms += xmm ? 1u : 0u;
        gprs += xmm ? 0u : 1u;
        stack += from == BUSTER_WF_B2_REG_NONE && i < k ? 1u : 0u;
    }
    WfOptPhysMop at = { .flags = BUSTER_WF_PMOP_F_MEM_FRAME };
    // Above rbp: the saved rbp, the pushes before it and the return address.
    at.disp = (int32_t)(8u * (2u + (uint32_t)__builtin_popcount(f->callee_mask) + stack));
    uint8_t reg = pm->dst_reg;
    if (from == BUSTER_WF_B2_REG_NONE)
    {
        reg = reg == BUSTER_WF_B2_REG_NONE ? (uint8_t)BUSTER_WF_B2_GPR_RAX : reg;
        wf_fin_load(f, &at, reg, pm->width, 0u, 0u, 0u);
        from = reg;
    }
    if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
    {
        wf_fin_copy(f, pm->dst_reg, from, pm->width);
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
    {
        at.disp = pm->disp;
        wf_fin_store(f, &at, from, pm->width, 0u, 0u, 0u);
    }
}

_Static_assert(WF_ENC_VPSRAD - WF_ENC_VPAND == WF_VEC_PSRAD - WF_VEC_PAND && WF_ENC_VCMPPS - WF_ENC_VPAND == WF_VEC_CMPPS - WF_VEC_PAND &&
                   WF_ENC_VPSHUFB - WF_ENC_VPAND == WF_VEC_PSHUFB - WF_VEC_PAND && WF_ENC_SHA256MSG2 - WF_ENC_VPAND == WF_VEC_SHA256MSG2 - WF_VEC_PAND,
               "vec.bin's instructions are in the order of enum WfOptVec");

// A vector operation: a move between a vector register and another, or one instruction.
static void wf_fin_vec(WfFin* f, const WfOptPhysMop* pm)
{
    const uint32_t what = wf_ir_vec_what((uint32_t)pm->imm32);
    const uint8_t dst = pm->dst_reg;
    const uint8_t s0 = pm->src0_reg;
    if (what == WF_VEC_FROM_INT)
    {
        (void)wf_fin_put(f, pm->cc_scale == 8u ? WF_ENC_VMOVQ : WF_ENC_VMOVD, 16u, wf_fin_lane(dst), s0);
    }
    else if (what == WF_VEC_TO_INT)
    {
        wf_fin_put(f, pm->width == 8u ? WF_ENC_VMOVQ : WF_ENC_VMOVD, 16u, wf_fin_lane(s0), dst)->flags = BUSTER_WF_CORPUS_ENC_F_STORE;
    }
    else if (what == WF_VEC_FROM_FP || what == WF_VEC_TO_FP)
    {
        wf_fin_copy(f, dst, s0, 16u);
    }
    else if (what == WF_VEC_PSHUFD)
    {
        wf_fin_put(f, WF_ENC_VPSHUFD, 16u, wf_fin_lane(dst), wf_fin_lane(s0))->imm = (int32_t)wf_ir_vec_imm((uint32_t)pm->imm32);
    }
    else if (what == WF_VEC_PMOVMSKB)
    {
        (void)wf_fin_put(f, WF_ENC_VPMOVMSKB, 4u, dst, wf_fin_lane(s0));
    }
    else if (what < WF_VEC_COUNT && wf_ir_vec_shapes[what] == WF_VEC_SHAPE_SHIFT && (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
    {
        WfCorpusEncInsn* const in = wf_fin_put(f, (uint8_t)(WF_ENC_VPAND + (what - WF_VEC_PAND)), 16u,
                                               BUSTER_WF_CORPUS_REG_NONE, wf_fin_lane(s0));
        in->flags = BUSTER_WF_CORPUS_ENC_F_IMM;
        in->vvvv = wf_fin_lane(dst);
        in->imm = (int32_t)wf_ir_vec_imm((uint32_t)pm->imm32);
    }
    else if (what < WF_VEC_COUNT && wf_ir_vec_sse[what] != 0u)
    {
        WfCorpusEncInsn* const in = wf_fin_put(f, (uint8_t)(WF_ENC_VPAND + (what - WF_VEC_PAND)), 16u, wf_fin_lane(dst), wf_fin_lane(pm->src1_reg));
        in->vvvv = wf_fin_lane(s0);
        in->imm = (int32_t)wf_ir_vec_imm((uint32_t)pm->imm32);
    }
    else
    {
        wf_fin_fail(f, "a vector operation without a baseline instruction", pm->op);
    }
}

static void wf_fin_epilogue(WfFin* f)
{
    (void)wf_fin_put(f, WF_ENC_LEAVE, 0u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_CORPUS_REG_NONE);
    for (uint32_t m = f->callee_mask; m != 0u; m &= ~(UINT32_C(0x80000000) >> __builtin_clz(m)))
    {
        (void)wf_fin_put(f, WF_ENC_POP, 8u, BUSTER_WF_CORPUS_REG_NONE, (uint8_t)(31u - (uint32_t)__builtin_clz(m)));
    }
    (void)wf_fin_put(f, WF_ENC_RET, 0u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_CORPUS_REG_NONE);
}

// Everything but the terminators that name blocks.
static void wf_fin_mop(WfFin* f, const WfOptPhysMop* pm, const WfOptPhysCert* cert)
{
    const WfOptFunc* const fn = f->fn;
    const uint8_t dst = pm->dst_reg;
    const uint8_t s0 = pm->src0_reg;
    const uint8_t s1 = pm->src1_reg;
    const uint8_t s2 = pm->idx_reg;
    const uint8_t w = pm->width;
    const uint8_t w32 = wf_fin_w32(w);
    const uint8_t src_width = wf_b2_unpack_cc(pm->cc_scale);
    const uint32_t imm = (uint32_t)pm->imm32;
    // The operation K-Match selected, whose values say what the registers hold; NULL for one the allocator added.
    const WfOptMop* const m = cert->vmop != BUSTER_WF_B2_VMOP_NONE ? &f->out->vmops[cert->vmop] : NULL;
    const uint8_t src0_ty = m != NULL ? wf_fin_val_ty(fn, m->v_src0) : (uint8_t)WF_IR_TY_VOID;
    const bool rip = (pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u;
    const bool src_f32 = src0_ty == WF_IR_TY_F32;
    WfCorpusEncInsn* in;
    if (w == 16u && ((pm->op >= WF_MOP2_ADD_RR && pm->op <= WF_MOP2_TEST_RI) || pm->op == WF_MOP2_SEXT_RR || pm->op == WF_MOP2_SEXT_RM))
    {
        wf_fin_put_call(f, f->helper_sym + WF_FIN_I128);
    }
    else if (w == 16u && (pm->op == WF_MOP2_ZEXT_RR || pm->op == WF_MOP2_ZEXT_RM))
    {
        // A move of the low half to a vector register clears the high one.
        wf_fin_convert(f, pm, pm->op == WF_MOP2_ZEXT_RR ? WF_ENC_VMOVQ : WF_ENC_VMOVS, pm->op == WF_MOP2_ZEXT_RR ? 16u : 8u, false);
    }
    else if (wf_fin_alu[pm->op].op != 0u)
    {
        wf_fin_alu_op(f, pm);
    }
    else
    {
        switch (pm->op)
        {
            case WF_MOP2_NOP:
            case WF_MOP2_MOV_UNDEF:
            case WF_MOP2_VA_END:
            case WF_MOP2_INLINE_ASM:
                break;
            case WF_MOP2_MOV_RR:
            case WF_MOP2_TRUNC:
            case WF_MOP2_BITCAST:
                wf_fin_copy(f, dst, s0, w);
                break;
            case WF_MOP2_ARG_MOV:
                wf_fin_arg(f, pm);
                break;
            case WF_MOP2_MOV_RI32:
                wf_fin_put_imm(f, WF_ENC_MOV, w32, dst, pm->disp);
                break;
            case WF_MOP2_MOV_RI64:
                if (w == 8u)
                {
                    in = wf_fin_put(f, WF_ENC_MOVABS, 8u, BUSTER_WF_CORPUS_REG_NONE, dst);
                    in->disp = pm->disp;
                    in->imm = pm->imm32;
                }
                else
                {
                    wf_fin_put_imm(f, WF_ENC_MOV, 4u, dst, pm->disp);
                }
                break;
            case WF_MOP2_MOV_FCONST:
            {
                const WfOptConst128 c = w == 16u ? fn->const_pool[(uint32_t)pm->disp] : (WfOptConst128){ .lo = (uint32_t)(pm->disp | pm->imm32) };
                const bool zero = c.lo == 0u && c.hi == 0u;
                in = wf_fin_put(f, zero ? WF_ENC_VXORPS : wf_fin_mov_op(dst, w), zero ? 16u : w, wf_fin_lane(dst), wf_fin_lane(dst));
                in->vvvv = in->op == WF_ENC_VXORPS ? in->reg : in->vvvv;
                if (in->op != WF_ENC_VXORPS)
                {
                    wf_fin_fconst(f, in);
                }
                break;
            }
            case WF_MOP2_LEA_RIP:
                wf_fin_mem(f, wf_fin_put(f, WF_ENC_LEA, 8u, dst, 0u), pm, 0u, 0u, imm);
                break;
            case WF_MOP2_LEA_BLOCK:
                wf_fin_block_address(f, dst, imm);
                break;
            case WF_MOP2_LEA_FRAME:
            case WF_MOP2_LEA_SIB:
                wf_fin_mem(f, wf_fin_put(f, WF_ENC_LEA, w32, dst, 0u), pm, s0, s1, BUSTER_WF_IR_SYM_NONE);
                break;
            case WF_MOP2_XCHG_RR:
                if (dst < BUSTER_WF_B2_XMM_BASE)
                {
                    (void)wf_fin_put(f, WF_ENC_XCHG, 8u, dst, s0);
                }
                else
                {
                    for (uint32_t i = 0u; i < 3u; i += 1u)
                    {
                        in = wf_fin_put(f, WF_ENC_VXORPS, 16u, wf_fin_lane(i == 1u ? s0 : dst), wf_fin_lane(i == 1u ? dst : s0));
                        in->vvvv = in->reg;
                    }
                }
                break;
            case WF_MOP2_SPILL_STORE:
                wf_fin_store(f, pm, s0, s0 < BUSTER_WF_B2_XMM_BASE ? w32 : w, 0u, 0u, 0u);
                break;
            case WF_MOP2_RELOAD_LOAD:
                wf_fin_load(f, pm, dst, dst < BUSTER_WF_B2_XMM_BASE ? w32 : w, 0u, 0u, 0u);
                break;
            case WF_MOP2_LOAD:
            case WF_MOP2_ATOMIC_LOAD:
                wf_fin_load(f, pm, dst, w, s0, s1, imm);
                break;
            case WF_MOP2_STORE:
                wf_fin_store(f, pm, s2, w, s0, s1, imm);
                break;
            case WF_MOP2_STK_ARG:
            {
                WfOptPhysMop at = { .op = pm->op, .disp = pm->disp };
                wf_fin_store(f, &at, s0, s0 < BUSTER_WF_B2_XMM_BASE ? 8u : w, BUSTER_WF_B2_GPR_RSP, BUSTER_WF_CORPUS_REG_NONE, 0u);
                break;
            }
            case WF_MOP2_STORE_MI:
            case WF_MOP2_RMW_ADD:
            case WF_MOP2_RMW_SUB:
            case WF_MOP2_RMW_AND:
            case WF_MOP2_RMW_OR:
            case WF_MOP2_RMW_XOR:
            {
                static const uint8_t rmw[] = { WF_ENC_ADD, WF_ENC_SUB, WF_ENC_AND, WF_ENC_OR, WF_ENC_XOR };
                const bool has_imm = (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
                in = wf_fin_put(f, pm->op == WF_MOP2_STORE_MI ? (uint8_t)WF_ENC_MOV : rmw[pm->op - WF_MOP2_RMW_ADD], w,
                                has_imm ? BUSTER_WF_CORPUS_REG_NONE : s2, 0u);
                in->flags = has_imm ? BUSTER_WF_CORPUS_ENC_F_IMM : BUSTER_WF_CORPUS_ENC_F_STORE;
                in->imm = has_imm ? pm->imm32 : 0;
                wf_fin_mem(f, in, pm, s0, s1, has_imm ? BUSTER_WF_IR_SYM_NONE : imm);
                break;
            }
            case WF_MOP2_PARAM_IN:
                wf_fin_param(f, pm);
                break;
            case WF_MOP2_ALL_DYN:
                in = wf_fin_put(f, WF_ENC_SUB, 8u, s0, BUSTER_WF_B2_GPR_RSP);
                in->flags = BUSTER_WF_CORPUS_ENC_F_STORE;
                (void)wf_fin_put(f, WF_ENC_MOV, 8u, dst, BUSTER_WF_B2_GPR_RSP);
                break;
            case WF_MOP2_MUL_RI:
                in = wf_fin_put(f, WF_ENC_IMUL_IMM, w32, dst, s0);
                in->imm = pm->disp;
                break;
            case WF_MOP2_SHLX:
            case WF_MOP2_SHRX:
            case WF_MOP2_SARX:
                if ((pm->cc_scale & 0x3Fu) == BUSTER_WF_B2_ROT_RORX)
                {
                    in = wf_fin_put(f, WF_ENC_RORX, w32, dst, s0);
                    in->imm = pm->disp;
                }
                else if ((pm->cc_scale & 0x3Fu) == BUSTER_WF_B2_ROT_TW)
                {
                    const uint8_t rop = pm->op == WF_MOP2_SHLX ? (uint8_t)WF_ENC_ROL : (uint8_t)WF_ENC_ROR;
                    wf_fin_copy(f, dst, s0, w);
                    if ((pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
                    {
                        in = wf_fin_put(f, rop, w, BUSTER_WF_CORPUS_REG_NONE, dst);
                        in->flags = BUSTER_WF_CORPUS_ENC_F_IMM;
                        in->imm = pm->disp;
                    }
                    else
                    {
                        in = wf_fin_put(f, rop, w, BUSTER_WF_B2_GPR_RCX, dst);
                        in->flags = BUSTER_WF_CORPUS_ENC_F_STORE;
                    }
                }
                else
                {
                    in = wf_fin_put(f, (uint8_t)(WF_ENC_SHLX + (pm->op - WF_MOP2_SHLX)), w32, dst, s0);
                    in->vvvv = s1;
                }
                break;
            case WF_MOP2_ANDN:
                in = wf_fin_put(f, WF_ENC_ANDN, w32, dst, s1);
                in->vvvv = s0;
                break;
            case WF_MOP2_BLSR:
            case WF_MOP2_BLSI:
                in = wf_fin_put(f, pm->op == WF_MOP2_BLSR ? WF_ENC_BLSR : WF_ENC_BLSI, w32, BUSTER_WF_CORPUS_REG_NONE, s0);
                in->vvvv = dst;
                break;
            case WF_MOP2_NEG:
            case WF_MOP2_NOT:
                wf_fin_copy(f, dst, s0, w);
                (void)wf_fin_put(f, pm->op == WF_MOP2_NEG ? WF_ENC_NEG : WF_ENC_NOT, w32, BUSTER_WF_CORPUS_REG_NONE, dst);
                break;
            case WF_MOP2_IDIV:
            case WF_MOP2_IREM:
            case WF_MOP2_UDIV:
            case WF_MOP2_UREM:
            {
                const bool is_signed = pm->op == WF_MOP2_IDIV || pm->op == WF_MOP2_IREM;
                if (pm->cc_scale == BUSTER_WF_B2_HIGH_PRODUCT)
                {
                    (void)wf_fin_put(f, is_signed ? WF_ENC_IMUL1 : WF_ENC_MUL1, w32, BUSTER_WF_CORPUS_REG_NONE, s1);
                }
                else if (is_signed)
                {
                    (void)wf_fin_put(f, w32 == 8u ? WF_ENC_CQO : WF_ENC_CDQ, 0u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_CORPUS_REG_NONE);
                    (void)wf_fin_put(f, WF_ENC_IDIV, w32, BUSTER_WF_CORPUS_REG_NONE, s1);
                }
                else
                {
                    (void)wf_fin_put(f, WF_ENC_XOR, 4u, BUSTER_WF_B2_GPR_RDX, BUSTER_WF_B2_GPR_RDX);
                    (void)wf_fin_put(f, WF_ENC_DIV, w32, BUSTER_WF_CORPUS_REG_NONE, s1);
                }
                break;
            }
            case WF_MOP2_SETCC:
                wf_fin_put(f, WF_ENC_SETCC, 1u, BUSTER_WF_CORPUS_REG_NONE, dst)->cc_scale = wf_fin_cc(src_width);
                break;
            case WF_MOP2_ZEXT_RR:
            case WF_MOP2_ZEXT_RM:
            case WF_MOP2_SEXT_RR:
            case WF_MOP2_SEXT_RM:
            {
                const bool sext = pm->op == WF_MOP2_SEXT_RR || pm->op == WF_MOP2_SEXT_RM;
                const uint8_t op = src_width == 1u   ? (uint8_t)(sext ? WF_ENC_MOVSX8 : WF_ENC_MOVZX8)
                                   : src_width == 2u ? (uint8_t)(sext ? WF_ENC_MOVSX16 : WF_ENC_MOVZX16)
                                   : sext            ? (uint8_t)WF_ENC_MOVSXD
                                                     : (uint8_t)WF_ENC_MOV;
                wf_fin_convert(f, pm, op, sext ? w32 : 4u, false);
                break;
            }
            case WF_MOP2_FPTRUNC:
            case WF_MOP2_FPEXT_RR:
            case WF_MOP2_FPEXT_RM:
                wf_fin_convert(f, pm, w == 8u ? WF_ENC_VCVTSS2SD : WF_ENC_VCVTSD2SS, 16u, true);
                if (w > 8u || (pm->op == WF_MOP2_FPTRUNC && src0_ty != WF_IR_TY_F64))
                {
                    wf_fin_fail(f, "a long double conversion", pm->op);
                }
                break;
            case WF_MOP2_SITOFP_RR:
            case WF_MOP2_SITOFP_RM:
                wf_fin_convert(f, pm, src_width == 8u ? WF_ENC_VCVTSI2S_64 : WF_ENC_VCVTSI2S_32, w, true);
                break;
            case WF_MOP2_UITOFP:
                wf_fin_convert(f, pm, WF_ENC_VCVTSI2S_64, w, true);
                break;
            case WF_MOP2_FPTOSI:
            case WF_MOP2_FPTOUI:
                wf_fin_convert(f, pm, src_f32 ? WF_ENC_VCVTTSS2SI : WF_ENC_VCVTTSD2SI, pm->op == WF_MOP2_FPTOUI ? 8u : w32, false);
                break;
            case WF_MOP2_FNEG:
                in = wf_fin_put(f, WF_ENC_VXORPS, 16u, wf_fin_lane(dst), 0u);
                in->vvvv = wf_fin_lane(s0);
                wf_fin_fconst(f, in);
                break;
            case WF_MOP2_I128_MAKE:
                wf_fin_copy(f, dst, s0, 8u);
                in = wf_fin_put(f, WF_ENC_VPINSRQ, 16u, wf_fin_lane(dst), s1);
                in->vvvv = in->reg;
                in->imm = 1;
                break;
            case WF_MOP2_I128_LO:
                wf_fin_copy(f, dst, s0, 8u);
                break;
            case WF_MOP2_I128_HI:
                in = wf_fin_put(f, WF_ENC_VPEXTRQ, 16u, wf_fin_lane(s0), dst);
                in->flags = BUSTER_WF_CORPUS_ENC_F_STORE;
                in->imm = 1;
                break;
            case WF_MOP2_MEMCPY:
            case WF_MOP2_MEMMOVE:
            case WF_MOP2_MEMSET:
                wf_fin_put_call(f, f->helper_sym + WF_FIN_MEMCPY + (pm->op - WF_MOP2_MEMCPY));
                break;
            case WF_MOP2_VA_START:
            case WF_MOP2_VA_ARG:
            case WF_MOP2_VA_COPY:
                wf_fin_put_call(f, f->helper_sym + WF_FIN_VA_START + (pm->op - WF_MOP2_VA_START));
                break;
            case WF_MOP2_COPY:
            case WF_MOP2_FILL:
                wf_fin_pieces(f, pm, pm->op == WF_MOP2_FILL);
                break;
            case WF_MOP2_WIDE:
                wf_fin_put_call(f, f->helper_sym + WF_FIN_I128);
                break;
            case WF_MOP2_RESULT:
            {
                if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u)
                {
                    const uint8_t first = wf_ir_abi_part(pm->cc_scale, 0u) > 1u ? (uint8_t)BUSTER_WF_B2_XMM_BASE : (uint8_t)BUSTER_WF_B2_GPR_RAX;
                    wf_fin_store(f, pm, first, 8u, 0u, 0u, 0u);
                }
                else if (dst != BUSTER_WF_B2_REG_NONE)
                {
                    wf_fin_copy(f, dst, pm->cc_scale, w);
                }
                else
                {
                    wf_fin_store(f, pm, pm->cc_scale, w, 0u, 0u, 0u);
                }
                break;
            }
            case WF_MOP2_ATOMIC_STORE:
            case WF_MOP2_ATOMIC_RMW:
            case WF_MOP2_ATOMIC_CAS:
            {
                // Fetch-and-subtract negates first; the bitwise ones, which need a loop, are its compare-and-exchange.
                const uint32_t kind = pm->op == WF_MOP2_ATOMIC_STORE ? (uint32_t)WF_IR_RMW_XCHG : imm;
                const bool cas = pm->op == WF_MOP2_ATOMIC_CAS;
                const bool add = !cas && (kind == WF_IR_RMW_ADD || kind == WF_IR_RMW_SUB);
                const uint8_t value = cas ? s2 : s1;
                WfOptPhysMop at = { .op = pm->op };
                if (!cas && kind == WF_IR_RMW_SUB)
                {
                    (void)wf_fin_put(f, WF_ENC_NEG, w32, BUSTER_WF_CORPUS_REG_NONE, value);
                }
                in = wf_fin_put(f,
                                add                                 ? (uint8_t)WF_ENC_LOCK_XADD
                                : !cas && kind == WF_IR_RMW_XCHG ? (uint8_t)WF_ENC_XCHG
                                                                    : (uint8_t)WF_ENC_LOCK_CMPXCHG,
                                w, value, 0u);
                in->flags = BUSTER_WF_CORPUS_ENC_F_STORE;
                wf_fin_mem(f, in, &at, s0, BUSTER_WF_CORPUS_REG_NONE, 0u);
                if (pm->op == WF_MOP2_ATOMIC_RMW && dst != BUSTER_WF_B2_REG_NONE)
                {
                    wf_fin_copy(f, dst, value, w);
                }
                break;
            }
            case WF_MOP2_X86:
                if (imm == WF_X86_BSWAP)
                {
                    wf_fin_copy(f, dst, s0, w);
                    (void)wf_fin_put(f, WF_ENC_BSWAP, w, BUSTER_WF_CORPUS_REG_NONE, dst);
                }
                else if (imm <= WF_X86_LAST_BIN)
                {
                    static const uint8_t insns[WF_X86_LAST_BIN + 1] = {
                        [WF_X86_BSF] = WF_ENC_TZCNT,
                        [WF_X86_BSR] = WF_ENC_BSR,
                        [WF_X86_TZCNT] = WF_ENC_TZCNT,
                        [WF_X86_LZCNT] = WF_ENC_LZCNT,
                        [WF_X86_POPCNT] = WF_ENC_POPCNT,
                        [WF_X86_BZHI] = WF_ENC_BZHI,
                    };
                    in = wf_fin_put(f, insns[imm], w, dst, s0);
                    in->vvvv = imm == WF_X86_BZHI ? s1 : in->vvvv;
                }
                else if (imm > WF_X86_LAST_SYS)
                {
                    wf_fin_put_call(f, f->helper_sym + WF_FIN_X86);
                }
                else if (imm != WF_X86_KEEP)
                {
                    const WfOptPhysMop at = { .op = pm->op };
                    in = wf_fin_put(f, (uint8_t)(WF_ENC_PREFETCHNTA + (imm - WF_X86_PREFETCHNTA)), 0u, BUSTER_WF_CORPUS_REG_NONE, 0u);
                    wf_fin_mem(f, in, &at, s0, BUSTER_WF_CORPUS_REG_NONE, 0u);
                }
                break;
            case WF_MOP2_X86_SYS:
                wf_fin_put_call(f, f->helper_sym + WF_FIN_X86);
                break;
            case WF_MOP2_VEC:
                wf_fin_vec(f, pm);
                break;
            case WF_MOP2_MASK_IN:
                wf_fin_fail(f, "a gather's or a scatter's mask", pm->op);
                break;
            case WF_MOP2_FENCE:
                (void)wf_fin_put(f, WF_ENC_MFENCE, 0u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_CORPUS_REG_NONE);
                break;
            case WF_MOP2_CALL_REL:
                if ((pm->cc_scale & BUSTER_WF_B2_CALL_KERNEL) != 0u)
                {
                    wf_fin_put_call(f, f->helper_sym + WF_FIN_X86);
                    break;
                }
                if (imm >= f->mod->sym_count)
                {
                    wf_fin_fail(f, "a call has no symbol", pm->op);
                }
                wf_fin_put_call(f, imm);
                break;
            case WF_MOP2_CALL_IND:
                in = wf_fin_put(f, WF_ENC_CALL_RM, 8u, BUSTER_WF_CORPUS_REG_NONE, s0);
                if ((pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u)
                {
                    wf_fin_mem(f, in, pm, 0u, 0u, BUSTER_WF_IR_SYM_NONE);
                }
                break;
            case WF_MOP2_RET:
                if (s0 != BUSTER_WF_B2_REG_NONE && src0_ty != WF_IR_TY_AGG)
                {
                    wf_fin_copy(f, s0 < BUSTER_WF_B2_XMM_BASE ? (uint8_t)BUSTER_WF_B2_GPR_RAX : (uint8_t)BUSTER_WF_B2_XMM_BASE, s0, w == 16u ? 16u : 8u);
                }
                wf_fin_epilogue(f);
                break;
            case WF_MOP2_UD2:
                (void)wf_fin_put(f, WF_ENC_UD2, 0u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_CORPUS_REG_NONE);
                break;
            default:
                wf_fin_fail(f, rip ? "an unknown op with a symbol" : "an unknown op", pm->op);
                break;
        }
    }
}

// ---------------------------------------------------------------------------
// Control flow
// ---------------------------------------------------------------------------

static void wf_fin_edge_moves(WfFin* f, uint32_t edge)
{
    const WfOptB2FuncOut* const out = f->out;
    for (uint32_t i = 0u; i < out->edge_mop_cnt[edge]; i += 1u)
    {
        wf_fin_mop(f, &out->edge_mops[out->edge_mop_off[edge] + i], &out->edge_certs[out->edge_mop_off[edge] + i]);
        f->edge_mops += 1u;
    }
}

// The label the branch on edge EDGE of a block with several successors goes to: the block, whose only predecessor's moves
// it starts with, or a stub that makes the moves first.
static uint32_t wf_fin_edge_label(WfFin* f, uint32_t edge)
{
    const uint32_t target = f->fn->succs[edge];
    uint32_t label = f->label_base + target;
    if (f->out->edge_mop_cnt[edge] != 0u && f->fn->blocks[target].pred_count > 1u)
    {
        WfFinStub* const stub = (WfFinStub*)wf_corpus_vec_add(&f->stubs, 1u, sizeof(*stub));
        if (stub != NULL)
        {
            *stub = (WfFinStub){ .label = f->label_count, .edge = edge, .target_label = label };
        }
        label = f->label_count;
        f->label_count += 1u;
    }
    return label;
}

// A switch on INDEX_REG: compares when the cases are sparse, else a range check and a table.
static void wf_fin_switch(WfFin* f, const WfOptBlock* blk, uint8_t index_reg)
{
    const WfOptFunc* const fn = f->fn;
    const uint32_t term = blk->inst_off + blk->inst_count - 1u;
    const uint32_t first = wf_ir_aux_lo(fn->aux[term].imm_u64);
    const uint32_t cases = wf_ir_aux_hi(fn->aux[term].imm_u64);
    const uint8_t width = wf_fin_w32(wf_b2_type_width(wf_fin_val_ty(fn, fn->insts[term].op0)));
    const uint32_t def = wf_fin_edge_label(f, blk->succ_off);
    // The cases are sorted.
    const int64_t lo = cases != 0u ? fn->switch_cases[first].value : 0;
    const int64_t hi = cases != 0u ? fn->switch_cases[first + cases - 1u].value : 0;
    const uint64_t span = (uint64_t)hi - (uint64_t)lo + 1u;
    if (cases >= 4u && span <= 4u * (uint64_t)cases && lo >= INT32_MIN / 16 && hi <= INT32_MAX / 16)
    {
        wf_fin_put_imm(f, WF_ENC_CMP, width, index_reg, (int32_t)lo);
        wf_fin_put_label(f, WF_ENC_JCC, def, 12u); // l
        wf_fin_put_imm(f, WF_ENC_CMP, width, index_reg, (int32_t)hi);
        wf_fin_put_label(f, WF_ENC_JCC, def, 15u); // g
        WfCorpusEncInsn* const in = wf_fin_put(f, WF_ENC_JMP_TABLE, 8u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_CORPUS_REG_NONE);
        in->index = index_reg;
        in->imm = (int32_t)f->tables.count;
        in->disp = (int32_t)(-8 * lo);
        WfCorpusEncTable* const table = (WfCorpusEncTable*)wf_corpus_vec_add(&f->tables, 1u, sizeof(*table));
        uint32_t* const entries = (uint32_t*)wf_corpus_vec_add(&f->entries, (uint32_t)span, 4u);
        if (table != NULL && entries != NULL)
        {
            *table = (WfCorpusEncTable){ .entry_first = f->entries.count - (uint32_t)span, .entry_count = (uint32_t)span };
            for (uint32_t i = 0u; i < span; i += 1u)
            {
                entries[i] = def;
            }
            for (uint32_t c = 0u; c < cases; c += 1u)
            {
                entries[(uint64_t)fn->switch_cases[first + c].value - (uint64_t)lo] = wf_fin_edge_label(f, blk->succ_off + 1u + c);
            }
        }
    }
    else
    {
        for (uint32_t c = 0u; c < cases; c += 1u)
        {
            const int64_t value = fn->switch_cases[first + c].value;
            if (width == 8u && value != (int32_t)value)
            {
                wf_fin_fail(f, "a case value above 32 bits", WF_MOP2_JMP_TABLE);
            }
            wf_fin_put_imm(f, WF_ENC_CMP, width, index_reg, (int32_t)value);
            wf_fin_put_label(f, WF_ENC_JCC, wf_fin_edge_label(f, blk->succ_off + 1u + c), 4u); // e
        }
        wf_fin_put_label(f, WF_ENC_JMP, def, 0u);
    }
}

// Block B's ops, then its terminator, given the label placed after it.
static void wf_fin_block(WfFin* f, uint32_t b, uint32_t next_label)
{
    const WfOptFunc* const fn = f->fn;
    const WfOptB2FuncOut* const out = f->out;
    const WfOptBlock* const blk = &fn->blocks[b];
    wf_fin_put_label(f, WF_ENC_LABEL, f->label_base + b, 0u);
    if (blk->pred_count == 1u)
    {
        const WfOptBlock* const pred = &fn->blocks[fn->preds[blk->pred_off]];
        for (uint32_t e = pred->succ_off; e < pred->succ_off + pred->succ_count && pred->succ_count > 1u; e += 1u)
        {
            if (fn->succs[e] == b)
            {
                wf_fin_edge_moves(f, e);
            }
        }
    }
    for (uint32_t i = 0u; i < out->bb_pmop_cnt[b]; i += 1u)
    {
        const uint32_t at = out->bb_pmop_off[b] + i;
        const WfOptPhysMop* const pm = &out->pmops[at];
        if (pm->op == WF_MOP2_JMP)
        {
            wf_fin_edge_moves(f, blk->succ_off);
            if (f->label_base + fn->succs[blk->succ_off] != next_label)
            {
                wf_fin_put_label(f, WF_ENC_JMP, f->label_base + fn->succs[blk->succ_off], 0u);
            }
        }
        else if (pm->op == WF_MOP2_JCC)
        {
            const uint8_t cc = wf_fin_cc(wf_b2_unpack_cc(pm->cc_scale));
            const uint32_t taken = wf_fin_edge_label(f, blk->succ_off);
            const uint32_t other = wf_fin_edge_label(f, blk->succ_off + 1u);
            if (cc != wf_b2_unpack_cc(pm->cc_scale))
            {
                wf_fin_put_label(f, WF_ENC_JCC, cc == 4u ? other : taken, 10u); // p: a NaN is unequal to anything
            }
            wf_fin_put_label(f, WF_ENC_JCC, taken == next_label ? other : taken, taken == next_label ? cc ^ 1u : cc);
            if (taken != next_label && other != next_label)
            {
                wf_fin_put_label(f, WF_ENC_JMP, other, 0u);
            }
        }
        else if (pm->op == WF_MOP2_JMP_TABLE)
        {
            const bool spilled = pm->src0_reg == BUSTER_WF_B2_REG_NONE;
            if (spilled)
            {
                wf_fin_load(f, pm, BUSTER_WF_B2_GPR_RAX, 8u, 0u, 0u, 0u);
            }
            wf_fin_switch(f, blk, spilled ? (uint8_t)BUSTER_WF_B2_GPR_RAX : pm->src0_reg);
        }
        else if (pm->op == WF_MOP2_JMP_IND)
        {
            // A computed goto's critical edges cannot be split, so its moves come before it.
            for (uint32_t e = blk->succ_off; e < blk->succ_off + blk->succ_count; e += 1u)
            {
                if (fn->blocks[fn->succs[e]].pred_count > 1u)
                {
                    wf_fin_edge_moves(f, e);
                }
            }
            WfCorpusEncInsn* const in = wf_fin_put(f, WF_ENC_JMP_RM, 8u, BUSTER_WF_CORPUS_REG_NONE, pm->src0_reg);
            if (pm->src0_reg == BUSTER_WF_B2_REG_NONE)
            {
                wf_fin_mem(f, in, pm, 0u, 0u, BUSTER_WF_IR_SYM_NONE);
            }
        }
        else
        {
            wf_fin_mop(f, pm, &out->pcerts[at]);
        }
    }
}

// Appends the function that F is at.
static void wf_fin_code(WfFin* f)
{
    const WfOptFunc* const fn = f->fn;
    const WfOptB2FuncOut* const out = f->out;
    f->label_base = f->label_count;
    f->label_count += fn->block_count;
    f->stubs.count = 0u;
    f->edge_mops = 0u;
    f->callee_mask = out->callee_saved_mask;
    const uint32_t first = f->insns.count;
    uint32_t outgoing = 0u;
    for (uint32_t i = 0u; i < out->pmop_count; i += 1u)
    {
        const uint32_t end = (uint32_t)out->pmops[i].disp + 8u;
        outgoing = out->pmops[i].op == WF_MOP2_STK_ARG && end > outgoing ? end : outgoing;
    }
    for (uint32_t m = f->callee_mask; m != 0u; m &= m - 1u)
    {
        (void)wf_fin_put(f, WF_ENC_PUSH, 8u, BUSTER_WF_CORPUS_REG_NONE, (uint8_t)__builtin_ctz(m));
    }
    (void)wf_fin_put(f, WF_ENC_PUSH, 8u, BUSTER_WF_CORPUS_REG_NONE, BUSTER_WF_B2_GPR_RBP);
    (void)wf_fin_put(f, WF_ENC_MOV, 8u, BUSTER_WF_B2_GPR_RBP, BUSTER_WF_B2_GPR_RSP);
    const uint32_t frame = (out->frame_bytes + outgoing + 15u) & ~15u;
    if (frame != 0u)
    {
        wf_fin_put_imm(f, WF_ENC_SUB, 8u, BUSTER_WF_B2_GPR_RSP, (int32_t)frame);
    }
    for (uint32_t i = 0u; i < out->rpo_count; i += 1u)
    {
        wf_fin_block(f, out->layout[i], i + 1u < out->rpo_count ? f->label_base + out->layout[i + 1u] : UINT32_MAX);
    }
    for (uint32_t i = 0u; i < f->stubs.count; i += 1u)
    {
        const WfFinStub stub = ((const WfFinStub*)f->stubs.data)[i];
        wf_fin_put_label(f, WF_ENC_LABEL, stub.label, 0u);
        wf_fin_edge_moves(f, stub.edge);
        wf_fin_put_label(f, WF_ENC_JMP, stub.target_label, 0u);
    }
    if (f->edge_mops != out->edge_mop_count)
    {
        wf_fin_fail(f, "an edge's moves were placed twice or not at all", WF_MOP2_NOP);
    }
    WfCorpusEncFunc* const func = (WfCorpusEncFunc*)wf_corpus_vec_add(&f->funcs, 1u, sizeof(*func));
    if (func != NULL)
    {
        *func = (WfCorpusEncFunc){ .sym_idx = fn->sym_id, .insn_count = f->insns.count - first };
    }
}

// Appends FN, which B2 allocated as OUT with its certificates.
static void wf_fin_func(WfFin* f, const WfOptFunc* fn, const WfOptB2FuncOut* out)
{
    f->fn = fn;
    f->out = out;
    if (out->wide_bytes != 0u)
    {
        // The stream has neither their registers nor their spill slots (#6125). No C program makes any yet.
        wf_fin_fail(f, "values of more than 16 bytes in registers", WF_MOP2_NOP);
    }
    else
    {
        wf_fin_code(f);
    }
}

// Writes the file, unless PATH is NULL, and frees F; false, after saying why, when it could not.
static bool wf_fin_finish(WfFin* f, const char* path)
{
    if (f->error[0] == '\0' && (f->insns.failed || f->funcs.failed || f->tables.failed || f->entries.failed || f->syms.failed ||
                                f->str.failed || f->stubs.failed))
    {
        snprintf(f->error, sizeof(f->error), "out of memory");
    }
    if (f->error[0] == '\0' && path != NULL)
    {
        WfCorpusEncHdr hdr = {
            .prefix = { .magic = BUSTER_WF_CORPUS_ENC_MAGIC, .version = BUSTER_WF_CORPUS_ENC_VERSION },
            .insn_count = f->insns.count,
            .func_count = f->funcs.count,
            .table_count = f->tables.count,
            .entry_count = f->entries.count,
            .sym_count = f->syms.count,
            .str_bytes = f->str.count,
            .label_count = f->label_count,
        };
        const WfCorpusPart parts[] = {
            { f->insns.data, (uint64_t)f->insns.count * sizeof(WfCorpusEncInsn) },
            { f->funcs.data, (uint64_t)f->funcs.count * sizeof(WfCorpusEncFunc) },
            { f->tables.data, (uint64_t)f->tables.count * sizeof(WfCorpusEncTable) },
            { f->entries.data, (uint64_t)f->entries.count * 4u },
            { f->syms.data, (uint64_t)f->syms.count * sizeof(WfCorpusEncSym) },
            { f->str.data, f->str.count },
        };
        if (!wf_corpus_write(path, &hdr, sizeof(hdr), parts, (uint32_t)(sizeof(parts) / sizeof(parts[0]))))
        {
            snprintf(f->error, sizeof(f->error), "cannot write '%.100s'", path);
        }
    }
    if (f->error[0] != '\0')
    {
        fprintf(stderr, "wf_opt_b2_test: --dump-enc: %s\n", f->error);
    }
    const bool ok = f->error[0] == '\0';
    free(f->insns.data);
    free(f->funcs.data);
    free(f->tables.data);
    free(f->entries.data);
    free(f->syms.data);
    free(f->str.data);
    free(f->stubs.data);
    return ok;
}
