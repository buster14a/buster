// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 4/5 Cold C17 Codegen & Semantics Module:
//   - Raw x86-64 SSE2 scalar FP (NaN-exact comparisons, int/u64 <-> float/double), movabs, rep movsb, bsr/bsf/bswap
//   - Bitfield load/store, C17 integer/FP/bool casts, SysV x86-64 variadic prologue & va_start/va_arg/va_copy
//   - Attributes/asm symbol renaming, WfArrayInfo & WfFnSig tables, __builtin_offsetof, _Generic
//   - Full C17 call lowering (indirect calls, >6 stack args, FP xmm0..7 + al=n_xmm, struct pass/return)
// Every function lives in .text.wf_cold (BUSTER_WF_PRESERVE_WARM) -> ZERO hot OpCache/L1I impact!
#ifndef BUSTER_C_WAVEFRONT_C17_COLD_C
#define BUSTER_C_WAVEFRONT_C17_COLD_C

#include "buster/compiler/c_wavefront_base.h"

// Forward declarations from c_wavefront_lower.c (included after this file's declarations or via lower.c):
static inline __attribute__((always_inline)) WfVal wf_lower_expr_slice(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg);
BUSTER_WF_HOT_BE_PM static WfVal wf_lower_expr_complex(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live);
static bool wf_parse_type_flat(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type);
static int64_t wf_eval_const_expr_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next);
static inline uint32_t wf_type_byte_size(const WfEngine* eng, uint32_t t);
static inline uint32_t wf_type_align(const WfEngine* eng, uint32_t t);
static inline __attribute__((always_inline)) WfVal wf_member_lookup(WfEngine* eng, uint32_t struct_id, uint32_t field_id);
BUSTER_WF_PRESERVE_WARM static uint32_t wf_intern_undef_sym_cold(WfEngine* eng, uint32_t ident_id);
BUSTER_WF_PRESERVE_WARM static void wf_call_save_regs_cold(WfEngine* eng, uint32_t save_mask);
BUSTER_WF_PRESERVE_WARM static void wf_call_restore_regs_cold(WfEngine* eng, uint32_t save_mask);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_unescape_str_cold(const uint8_t* sp, uint32_t slen, uint8_t* dp);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_parse_type_name_cold(WfEngine* eng, uint32_t cp, uint32_t end, uint32_t* out_ty);

// ---------------------------------------------------------------------------
// 1. Raw x86-64 Cold Emitters (movabs, rep movsb, SSE2 FP, bsr/bsf/bswap)
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_COLD
static void wf_emit_movabs_i64_cold(WfEngine* eng, uint8_t reg, uint64_t val)
{
    uint8_t b[10];
    b[0] = (uint8_t)(0x48u | ((reg >> 3) & 1u));
    b[1] = (uint8_t)(0xB8u | (reg & 7u));
    memcpy(b + 2, &val, 8u);
    wf_emit_raw_cold(eng, b, 10u);
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_rep_movsb_cold(WfEngine* eng, uint8_t dst_base, int32_t dst_disp, uint8_t src_base, int32_t src_disp, uint32_t nbytes)
{
    if (nbytes == 0u) return;
    // Fast inline copy for <= 8 bytes without touching rdi/rsi/rcx!
    if (nbytes == 8u || nbytes == 4u || nbytes == 2u || nbytes == 1u)
    {
        const uint32_t lop = nbytes == 8u ? WF_MOP_LOAD_DISP : (nbytes == 4u ? WF_MOP_LOAD_DISP : (nbytes == 2u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP8U));
        const uint32_t sop = nbytes == 8u ? WF_MOP_STORE_DISP : (nbytes == 4u ? WF_MOP_STORE_DISP : (nbytes == 2u ? WF_MOP_STORE_DISP16 : WF_MOP_STORE_DISP8));
        const uint32_t sz = nbytes == 8u ? 3u : 2u;
        wf_emit_mop_fast(eng, wf_mop_pack(lop, sz, WF_REG_R11, src_base, 0u, 0u, src_disp));
        wf_emit_mop_fast(eng, wf_mop_pack(sop, sz, WF_REG_R11, dst_base, 0u, 0u, dst_disp));
        return;
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDI, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RSI, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    const bool use_r10 = (dst_base == WF_REG_R11);
    const uint8_t s_tmp = use_r10 ? WF_REG_R10 : WF_REG_R11;
    if (use_r10) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
    const int32_t push_adj = use_r10 ? 32 : 24;
    const int32_t adj_src = src_base == WF_REG_RSP ? (src_disp + push_adj) : src_disp;
    const int32_t adj_dst = dst_base == WF_REG_RSP ? (dst_disp + push_adj) : dst_disp;
    if (src_base == WF_REG_RSP)
    {
        uint8_t leab[8] = { 0x4Cu, 0x8Du, (uint8_t)(0x84u | ((s_tmp & 7u) << 3)), 0x24u, 0, 0, 0, 0 }; // lea r10/r11, [rsp+disp32]
        memcpy(leab + 4, &adj_src, 4u);
        wf_emit_raw_cold(eng, leab, 8u);
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, s_tmp, src_base, 0u, 0u, adj_src));
    }
    if (dst_base == WF_REG_RSP)
    {
        uint8_t leab[8] = { 0x48u, 0x8Du, 0xBCu, 0x24u, 0, 0, 0, 0 }; // lea rdi, [rsp+disp32]
        memcpy(leab + 4, &adj_dst, 4u);
        wf_emit_raw_cold(eng, leab, 8u);
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDI, dst_base, 0u, 0u, adj_dst));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RSI, s_tmp, 0u, 0u, 0));
    if (use_r10) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, (int32_t)nbytes));
    static const uint8_t rep_movsb[2] = { 0xF3u, 0xA4u };
    wf_emit_raw_cold(eng, rep_movsb, 2u);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RSI, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDI, 0u, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static bool wf_ty_is_x87_struct(const WfEngine* eng, uint32_t ty)
{
    if ((ty & BUSTER_WF_TY_STRUCT) == 0u || (ty & BUSTER_WF_TY_PTR_MASK) != 0u || (ty & BUSTER_WF_TY_ARRAY) != 0u) return false;
    const uint32_t sid = (ty & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    if (sid == 0u || sid > eng->struct_count || eng->structs[sid].size != 16u) return false;
    const uint32_t fi = eng->structs[sid].first_field;
    if (fi == 0u) return false;
    const uint32_t fty = eng->struct_fields[fi].field_type;
    if (wf_ty_is_ldouble(fty)) return true;
    if ((fty & BUSTER_WF_TY_STRUCT) != 0u && (fty & BUSTER_WF_TY_PTR_MASK) == 0u && (fty & BUSTER_WF_TY_ARRAY) == 0u)
    {
        const uint32_t sid2 = (fty & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        if (sid2 != 0u && sid2 <= eng->struct_count && eng->structs[sid2].first_field != 0u)
        {
            return wf_ty_is_ldouble(eng->struct_fields[eng->structs[sid2].first_field].field_type);
        }
    }
    return false;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_x87_mem_cold(WfEngine* eng, uint8_t opcode, uint8_t reg_ext, uint8_t base, int32_t disp32)
{
    uint8_t b[10];
    uint32_t n = 0u;
    if ((base & 8u) != 0u) b[n++] = 0x41u;
    b[n++] = opcode;
    b[n++] = (uint8_t)(0x80u | ((reg_ext & 7u) << 3) | (base & 7u));
    if ((base & 7u) == 4u) b[n++] = 0x24u;
    memcpy(b + n, &disp32, 4u);
    n += 4u;
    wf_emit_raw_cold(eng, b, n);
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_ldouble_copy_cold(WfEngine* eng, uint8_t dst_base, int32_t dst_disp, uint8_t src_base, int32_t src_disp)
{
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, src_base, 0u, 0u, src_disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, dst_base, 0u, 0u, dst_disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, src_base, 0u, 0u, src_disp + 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, dst_base, 0u, 0u, dst_disp + 8));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_xmm_mov_gp_cold(WfEngine* eng, bool is_to_xmm, bool is_f64, uint8_t xmm, uint8_t gp)
{
    uint8_t b[6];
    uint32_t n = 0u;
    b[n++] = 0x66u;
    const uint8_t rex = (uint8_t)(0x40u | (is_f64 ? 8u : 0u) | (((xmm >> 3) & 1u) << 2) | ((gp >> 3) & 1u));
    if (rex != 0x40u) b[n++] = rex;
    b[n++] = 0x0Fu;
    b[n++] = is_to_xmm ? 0x6Eu : 0x7Eu;
    b[n++] = (uint8_t)(0xC0u | ((xmm & 7u) << 3) | (gp & 7u));
    wf_emit_raw_cold(eng, b, n);
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_xmm_mem_cold(WfEngine* eng, bool is_store, bool is_f64, uint8_t xmm, uint8_t base, int32_t disp32)
{
    uint8_t b[12];
    uint32_t n = 0u;
    b[n++] = is_f64 ? 0xF2u : 0xF3u;
    const uint8_t rex = (uint8_t)(0x40u | (((xmm >> 3) & 1u) << 2) | ((base >> 3) & 1u));
    if (rex != 0x40u) b[n++] = rex;
    b[n++] = 0x0Fu;
    b[n++] = is_store ? 0x11u : 0x10u;
    b[n++] = (uint8_t)(0x80u | ((xmm & 7u) << 3) | (base & 7u));
    if ((base & 7u) == 4u) b[n++] = 0x24u;
    memcpy(b + n, &disp32, 4u);
    n += 4u;
    wf_emit_raw_cold(eng, b, n);
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_arith_cold(WfEngine* eng, uint8_t tok_op, bool is_f64, uint8_t dst_gp, uint8_t lhs_gp, uint8_t rhs_gp)
{
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, lhs_gp);
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 1u, rhs_gp);
    uint8_t op = 0x58u; // ADD
    if (tok_op == WF_TOK_MINUS || tok_op == WF_TOK_SUB_ASSIGN) op = 0x5Cu;
    else if (tok_op == WF_TOK_STAR || tok_op == WF_TOK_MUL_ASSIGN) op = 0x59u;
    else if (tok_op == WF_TOK_SLASH || tok_op == WF_TOK_DIV_ASSIGN) op = 0x5Eu;
    const uint8_t insn[4] = { is_f64 ? 0xF2u : 0xF3u, 0x0Fu, op, 0xC1u };
    wf_emit_raw_cold(eng, insn, 4u);
    wf_emit_xmm_mov_gp_cold(eng, false, is_f64, 0u, dst_gp);
}

// 100% IEEE-754 NaN-exact floating-point comparison (sets dst_gp to 0 or 1 without clobbering any live reg!).
BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_cmp_cold(WfEngine* eng, uint8_t tok_op, bool is_f64, uint8_t dst_gp, uint8_t lhs_gp, uint8_t rhs_gp)
{
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, lhs_gp);
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 1u, rhs_gp);
    const bool swap = (tok_op == WF_TOK_LT || tok_op == WF_TOK_LE);
    uint8_t b[32];
    uint32_t n = 0u;
    if (is_f64) b[n++] = 0x66u;
    b[n++] = 0x0Fu;
    b[n++] = 0x2Eu;
    b[n++] = swap ? 0xC8u : 0xC1u; // ucomisd/ss xmm1,xmm0 or xmm0,xmm1
    const uint8_t rex_d = (uint8_t)(0x40u | ((dst_gp >> 3) & 1u));
    const uint8_t rm_d = (uint8_t)(0xC0u | (dst_gp & 7u));
    if (tok_op == WF_TOK_GT || tok_op == WF_TOK_LT)
    {
        // seta dst_b (CF=0 & ZF=0 -> false on NaN!)
        b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x97u; b[n++] = rm_d;
    }
    else if (tok_op == WF_TOK_GE || tok_op == WF_TOK_LE)
    {
        // setae dst_b (CF=0 -> false on NaN!)
        b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x93u; b[n++] = rm_d;
    }
    else if (tok_op == WF_TOK_EQ)
    {
        // sete dst_b; setnp r11b; and dst_b, r11b (false on NaN!)
        b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x94u; b[n++] = rm_d;
        b[n++] = 0x41u; b[n++] = 0x0Fu; b[n++] = 0x9Bu; b[n++] = 0xC3u;
        b[n++] = (uint8_t)(0x44u | ((dst_gp >> 3) & 1u)); b[n++] = 0x20u; b[n++] = (uint8_t)(0xD8u | (dst_gp & 7u));
    }
    else
    {
        // WF_TOK_NE: setne dst_b; setp r11b; or dst_b, r11b (true on NaN!)
        b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x95u; b[n++] = rm_d;
        b[n++] = 0x41u; b[n++] = 0x0Fu; b[n++] = 0x9Au; b[n++] = 0xC3u;
        b[n++] = (uint8_t)(0x44u | ((dst_gp >> 3) & 1u)); b[n++] = 0x08u; b[n++] = (uint8_t)(0xD8u | (dst_gp & 7u));
    }
    wf_emit_raw_cold(eng, b, n);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_neg_cold(WfEngine* eng, bool is_f64, uint8_t dst_gp, uint8_t src_gp)
{
    if (dst_gp != src_gp)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, is_f64 ? 3u : 2u, dst_gp, src_gp, 0u, 0u, 0));
    }
    if (is_f64)
    {
        wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x8000000000000000));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, dst_gp, WF_REG_R11, 0u, 0u, 0));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RI, 2u, dst_gp, 0u, 0u, 0u, (int32_t)UINT32_C(0x80000000)));
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_to_bool_cold(WfEngine* eng, bool is_f64, uint8_t dst_gp, uint8_t src_gp, bool invert)
{
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, src_gp);
    // xorpd xmm1, xmm1 (66 0F 57 C9); ucomisd/ss xmm0, xmm1
    uint8_t b[28];
    uint32_t n = 0u;
    b[n++] = 0x66u; b[n++] = 0x0Fu; b[n++] = 0x57u; b[n++] = 0xC9u;
    if (is_f64) b[n++] = 0x66u;
    b[n++] = 0x0Fu; b[n++] = 0x2Eu; b[n++] = 0xC1u;
    const uint8_t rex_d = (uint8_t)(0x40u | ((dst_gp >> 3) & 1u));
    const uint8_t rm_d = (uint8_t)(0xC0u | (dst_gp & 7u));
    if (invert)
    {
        // !x => (x == 0.0) => sete dst_b; setnp r11b; and dst_b, r11b (NaN is truthy so !NaN == 0!)
        b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x94u; b[n++] = rm_d;
        b[n++] = 0x41u; b[n++] = 0x0Fu; b[n++] = 0x9Bu; b[n++] = 0xC3u;
        b[n++] = (uint8_t)(0x44u | ((dst_gp >> 3) & 1u)); b[n++] = 0x20u; b[n++] = (uint8_t)(0xD8u | (dst_gp & 7u));
    }
    else
    {
        // (_Bool)x => (x != 0.0) => setne dst_b; setp r11b; or dst_b, r11b
        b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x95u; b[n++] = rm_d;
        b[n++] = 0x41u; b[n++] = 0x0Fu; b[n++] = 0x9Au; b[n++] = 0xC3u;
        b[n++] = (uint8_t)(0x44u | ((dst_gp >> 3) & 1u)); b[n++] = 0x08u; b[n++] = (uint8_t)(0xD8u | (dst_gp & 7u));
    }
    wf_emit_raw_cold(eng, b, n);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_conv_cold(WfEngine* eng, uint32_t dst_ty, uint32_t src_ty, uint8_t dst_gp, uint8_t src_gp)
{
    const bool dst_fp = wf_ty_is_float(dst_ty);
    const bool src_fp = wf_ty_is_float(src_ty);
    const bool dst_f64 = wf_ty_is_f64(dst_ty);
    const bool src_f64 = wf_ty_is_f64(src_ty);

    if (dst_fp && src_fp)
    {
        if (dst_f64 == src_f64)
        {
            if (dst_gp != src_gp) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, dst_f64 ? 3u : 2u, dst_gp, src_gp, 0u, 0u, 0));
            return;
        }
        wf_emit_xmm_mov_gp_cold(eng, true, src_f64, 0u, src_gp);
        const uint8_t cvt[4] = { src_f64 ? 0xF2u : 0xF3u, 0x0Fu, 0x5Au, 0xC0u };
        wf_emit_raw_cold(eng, cvt, 4u);
        wf_emit_xmm_mov_gp_cold(eng, false, dst_f64, 0u, dst_gp);
        return;
    }

    if (dst_fp && !src_fp)
    {
        const uint32_t ssz = wf_ty_size_log2(src_ty);
        const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
        if (ssz == 3u && suns)
        {
            // uint64_t -> float/double (exact round-to-nearest-even!)
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_R11, src_gp, 0u, 0u, 0));
            const uint8_t pfx = dst_f64 ? 0xF2u : 0xF3u;
            const uint8_t seq[30] = {
                0x4Du, 0x85u, 0xDBu,             // test r11, r11
                0x79u, 0x14u,                    // jns +20
                0x49u, 0xD1u, 0xEBu,             // shr r11, 1
                0x73u, 0x04u,                    // jnc +4
                0x49u, 0x83u, 0xCBu, 0x01u,      // or r11, 1
                pfx,   0x49u, 0x0Fu, 0x2Au, 0xC3u, // cvtsi2sd/ss xmm0, r11
                pfx,   0x0Fu, 0x58u, 0xC0u,      // addsd/ss xmm0, xmm0
                0xEBu, 0x05u,                    // jmp +5
                pfx,   0x49u, 0x0Fu, 0x2Au, 0xC3u, // cvtsi2sd/ss xmm0, r11
            };
            wf_emit_raw_cold(eng, seq, 30u);
            wf_emit_xmm_mov_gp_cold(eng, false, dst_f64, 0u, dst_gp);
            return;
        }
        // Normalize integer to full 64-bit signed value in r11:
        if (ssz == 0u) wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, suns ? 2u : 3u, WF_REG_R11, src_gp, 0u, 0u, 0));
        else if (ssz == 1u) wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, suns ? 2u : 3u, WF_REG_R11, src_gp, 0u, 0u, 0));
        else if (ssz == 2u) wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOV_RR : WF_MOP_MOVSXD_RR, suns ? 2u : 3u, WF_REG_R11, src_gp, 0u, 0u, 0));
        else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_R11, src_gp, 0u, 0u, 0));
        const uint8_t cvt[5] = { dst_f64 ? 0xF2u : 0xF3u, 0x49u, 0x0Fu, 0x2Au, 0xC3u }; // cvtsi2sd/ss xmm0, r11
        wf_emit_raw_cold(eng, cvt, 5u);
        wf_emit_xmm_mov_gp_cold(eng, false, dst_f64, 0u, dst_gp);
        return;
    }

    // FP -> integer / _Bool
    if (wf_ty_is_bool(dst_ty))
    {
        wf_emit_fp_to_bool_cold(eng, src_f64, dst_gp, src_gp, false);
        return;
    }
    wf_emit_xmm_mov_gp_cold(eng, true, src_f64, 0u, src_gp);
    const uint32_t dsz = wf_ty_size_log2(dst_ty);
    const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    if (dsz == 3u && duns)
    {
        // float/double -> uint64_t (handles values in [2^63, 2^64))!
        if (!src_f64)
        {
            static const uint8_t up[4] = { 0xF3u, 0x0Fu, 0x5Au, 0xC0u }; // cvtss2sd xmm0, xmm0
            wf_emit_raw_cold(eng, up, 4u);
        }
        wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x43e0000000000000)); // 2^63
        wf_emit_xmm_mov_gp_cold(eng, true, true, 1u, WF_REG_R11);
        static const uint8_t seq[27] = {
            0x66u, 0x0Fu, 0x2Eu, 0xC1u,         // ucomisd xmm0, xmm1
            0x73u, 0x07u,                       // jae +7
            0xF2u, 0x4Cu, 0x0Fu, 0x2Cu, 0xD8u,  // cvttsd2si r11, xmm0
            0xEBu, 0x0Eu,                       // jmp +14
            0xF2u, 0x0Fu, 0x5Cu, 0xC1u,         // subsd xmm0, xmm1
            0xF2u, 0x4Cu, 0x0Fu, 0x2Cu, 0xD8u,  // cvttsd2si r11, xmm0
            0x49u, 0x0Fu, 0xBAu, 0xEBu, 0x3Fu,  // bts r11, 63
        };
        wf_emit_raw_cold(eng, seq, 27u);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_gp, WF_REG_R11, 0u, 0u, 0));
        return;
    }
    const uint8_t cvt[5] = { src_f64 ? 0xF2u : 0xF3u, (uint8_t)(0x48u | (((dst_gp >> 3) & 1u) << 2)), 0x0Fu, 0x2Cu, (uint8_t)(0xC0u | ((dst_gp & 7u) << 3)) };
    wf_emit_raw_cold(eng, cvt, 5u);
    if (dsz == 0u) wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
    else if (dsz == 1u) wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
    else if (dsz == 2u && duns) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_clz_ctz_bswap_cold(WfEngine* eng, uint8_t kw, uint8_t dst_reg, uint8_t src_reg)
{
    uint8_t b[16];
    uint32_t n = 0u;
    if (kw == WF_TOK_KW_BUILTIN_CLZLL || kw == WF_TOK_KW_BUILTIN_CLZ)
    {
        const bool is64 = (kw == WF_TOK_KW_BUILTIN_CLZLL);
        const uint8_t rex = (uint8_t)(0x40u | (is64 ? 8u : 0u) | (((dst_reg >> 3) & 1u) << 2) | ((src_reg >> 3) & 1u));
        if (rex != 0x40u) b[n++] = rex;
        b[n++] = 0x0Fu; b[n++] = 0xBDu;
        b[n++] = (uint8_t)(0xC0u | ((dst_reg & 7u) << 3) | (src_reg & 7u));
        wf_emit_raw_cold(eng, b, n);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RI, 2u, dst_reg, 0u, 0u, 0u, is64 ? 63 : 31));
        return;
    }
    if (kw == WF_TOK_KW_BUILTIN_CTZLL || kw == WF_TOK_KW_BUILTIN_CTZ)
    {
        const bool is64 = (kw == WF_TOK_KW_BUILTIN_CTZLL);
        const uint8_t rex = (uint8_t)(0x40u | (is64 ? 8u : 0u) | (((dst_reg >> 3) & 1u) << 2) | ((src_reg >> 3) & 1u));
        if (rex != 0x40u) b[n++] = rex;
        b[n++] = 0x0Fu; b[n++] = 0xBCu;
        b[n++] = (uint8_t)(0xC0u | ((dst_reg & 7u) << 3) | (src_reg & 7u));
        wf_emit_raw_cold(eng, b, n);
        return;
    }
    if (dst_reg != src_reg)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, kw == WF_TOK_KW_BUILTIN_BSWAP64 ? 3u : 2u, dst_reg, src_reg, 0u, 0u, 0));
    }
    if (kw == WF_TOK_KW_BUILTIN_BSWAP16)
    {
        b[n++] = 0x66u;
        if (dst_reg >= 8u) b[n++] = 0x41u;
        b[n++] = 0xC1u; b[n++] = (uint8_t)(0xC0u | (dst_reg & 7u)); b[n++] = 0x08u;
        wf_emit_raw_cold(eng, b, n);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX16_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
    }
    else
    {
        const bool is64 = (kw == WF_TOK_KW_BUILTIN_BSWAP64);
        const uint8_t rex = (uint8_t)(0x40u | (is64 ? 8u : 0u) | ((dst_reg >> 3) & 1u));
        if (rex != 0x40u) b[n++] = rex;
        b[n++] = 0x0Fu; b[n++] = (uint8_t)(0xC8u | (dst_reg & 7u));
        wf_emit_raw_cold(eng, b, n);
    }
}

// ---------------------------------------------------------------------------
// 2. Bitfield Load/Store & Full C17 Type Casts
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_COLD
static void wf_emit_bitfield_load_cold(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
    const uint32_t ty = wf_val_type(v);
    const uint32_t boff = wf_ty_bf_off(ty);
    const uint32_t bw = wf_ty_bf_width(ty);
    const bool is_uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    const uint32_t ssz = ty & 3u;
    const uint8_t base = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
    const int32_t disp = wf_val_disp(v);
    const uint32_t lop = ssz == 0u ? WF_MOP_LOAD_DISP8U : (ssz == 1u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP);
    wf_emit_mop_fast(eng, wf_mop_pack(lop, ssz == 3u ? 3u : 2u, dst_reg, base, 0u, 0u, disp));
    if (is_uns)
    {
        if (boff > 0u) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)boff));
        if (bw < 64u)
        {
            const uint64_t mask = (UINT64_C(1) << bw) - 1u;
            if (bw <= 31u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, dst_reg, 0u, 0u, 0u, (int32_t)mask));
            }
            else
            {
                wf_emit_movabs_i64_cold(eng, WF_REG_R11, mask);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, dst_reg, WF_REG_R11, 0u, 0u, 0));
            }
        }
    }
    else
    {
        const uint32_t shl_amt = 64u - boff - bw;
        const uint32_t sar_amt = 64u - bw;
        if (shl_amt > 0u && shl_amt < 64u) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)shl_amt));
        if (sar_amt > 0u && sar_amt < 64u) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SAR_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)sar_amt));
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_bitfield_store_cold(WfEngine* eng, WfVal lhs, uint8_t val_reg)
{
    const uint32_t ty = wf_val_type(lhs);
    const uint32_t boff = wf_ty_bf_off(ty);
    const uint32_t bw = wf_ty_bf_width(ty);
    const uint32_t ssz = ty & 3u;
    const uint8_t base = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t disp = wf_val_disp(lhs);
    const uint64_t mask = bw >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << bw) - 1u);
    const uint64_t shifted_mask = mask << boff;

    static const uint8_t scratch_pool[4] = { WF_REG_RAX, WF_REG_RCX, WF_REG_RDX, WF_REG_R11 };
    uint8_t tmp = WF_REG_RAX;
    uint8_t rmw = WF_REG_RCX;
    uint32_t picked = 0u;
    for (uint32_t k = 0u; k < 4u && picked < 2u; k += 1u)
    {
        const uint8_t cand = scratch_pool[k];
        if (cand == val_reg || cand == base) continue;
        if (picked == 0u) tmp = cand;
        else rmw = cand;
        picked += 1u;
    }

    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, rmw, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, tmp, val_reg, 0u, 0u, 0));
    if (bw < 64u)
    {
        if (bw <= 31u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, tmp, 0u, 0u, 0u, (int32_t)mask));
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)(64u - bw)));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)(64u - bw)));
        }
    }
    if (boff > 0u) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)boff));

    const uint32_t lop = ssz == 0u ? WF_MOP_LOAD_DISP8U : (ssz == 1u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP);
    const uint32_t sop = ssz == 0u ? WF_MOP_STORE_DISP8 : (ssz == 1u ? WF_MOP_STORE_DISP16 : WF_MOP_STORE_DISP);
    wf_emit_mop_fast(eng, wf_mop_pack(lop, ssz == 3u ? 3u : 2u, rmw, base, 0u, 0u, disp));
    if (ssz <= 2u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, rmw, 0u, 0u, 0u, (int32_t)(uint32_t)(~shifted_mask)));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 2u, rmw, tmp, 0u, 0u, 0));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
        wf_emit_movabs_i64_cold(eng, tmp, ~shifted_mask);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, rmw, tmp, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, rmw, tmp, 0u, 0u, 0));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz == 3u ? 3u : 2u, rmw, base, 0u, 0u, disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, rmw, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));

    if (bw < 64u)
    {
        if ((ty & BUSTER_WF_TY_UNSIGNED) != 0u)
        {
            if (bw <= 31u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, val_reg, 0u, 0u, 0u, (int32_t)mask));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, val_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, val_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
            }
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, val_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SAR_RI, 3u, val_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
        }
    }
}

// ---------------------------------------------------------------------------
// 2b. Native 128-bit Integer (__int128 / unsigned __int128) Cold Codegen
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_WARM static WfVal wf_emit_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg);

BUSTER_WF_PRESERVE_COLD
static int32_t wf_i128_alloc_temp_cold(WfEngine* eng)
{
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    return eng->fn_next_slot;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_intern_cstr_undef_sym_cold(WfEngine* eng, const char* name)
{
    uint8_t padded[32];
    memset(padded, 0, sizeof(padded));
    const uint32_t len = (uint32_t)strlen(name);
    memcpy(padded, name, len < 24u ? len : 24u);
    const uint32_t h = wf_hash_24_u32(padded, len);
    const uint32_t id = (uint32_t)wf_intern_l2(eng, padded, len, h, 0u);
    uint32_t sym_idx = eng->ident_sym_idx[id];
    if (sym_idx == 0u) sym_idx = wf_intern_undef_sym_cold(eng, id);
    return sym_idx;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_i128_copy_cold(WfEngine* eng, uint8_t dbase, int32_t ddisp, uint8_t sbase, int32_t sdisp)
{
    uint8_t tmp = WF_REG_RAX;
    if (tmp == dbase || tmp == sbase) tmp = WF_REG_RCX;
    if (tmp == dbase || tmp == sbase) tmp = WF_REG_RDX;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, sbase, 0u, 0u, sdisp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, dbase, 0u, 0u, ddisp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, sbase, 0u, 0u, sdisp + 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, dbase, 0u, 0u, ddisp + 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    const bool src_is_128 = wf_ty_is_i128(src_ty);
    const bool dst_is_128 = wf_ty_is_i128(dst_ty);

    if (src_is_128 && dst_is_128)
    {
        return (src & ~((uint64_t)BUSTER_WF_TY_MASK << 8)) | ((uint64_t)(dst_ty & BUSTER_WF_TY_MASK) << 8);
    }

    if (dst_is_128)
    {
        const int32_t slot = wf_i128_alloc_temp_cold(eng);
        if (wf_ty_is_float(src_ty))
        {
            const bool is_f64 = wf_ty_is_f64(src_ty);
            const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
            const char* fn = is_f64 ? (duns ? "__fixunsdfti" : "__fixdfti") : (duns ? "__fixunssfti" : "__fixsfti");
            const uint32_t save_mask = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) |
                                       (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_R8) |
                                       (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10);
            wf_emit_load_lval(eng, src, WF_REG_R11);
            wf_call_save_regs_cold(eng, save_mask);
            wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, WF_REG_R11);
            const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, slot + 8));
            wf_call_restore_regs_cold(eng, save_mask);
            return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, slot);
        }
        const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u || (src_ty & BUSTER_WF_TY_PTR_MASK) != 0u || wf_ty_is_bool(src_ty);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
        const WfVal s64 = wf_emit_cast_cold(eng, src, wf_ty_scalar(3u, suns), WF_REG_RAX);
        wf_emit_load_lval(eng, s64, WF_REG_RAX);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
        if (suns)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RDX, WF_REG_RDX, 0u, 0u, 0));
        }
        else
        {
            static const uint8_t cqo_bytes[2] = { 0x48u, 0x99u };
            wf_emit_raw_cold(eng, cqo_bytes, 2u);
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, slot + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
        return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, slot);
    }

    // src is i128, dst is scalar / _Bool / float / pointer:
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    const int32_t sdisp = wf_val_disp(src);
    if (wf_ty_is_bool(dst_ty))
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, sbase, 0u, 0u, sdisp + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, sbase, 0u, 0u, sdisp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, dst_reg, WF_REG_R11, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_NE, 0u, 0));
        return wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }
    if (wf_ty_is_float(dst_ty))
    {
        const bool is_f64 = wf_ty_is_f64(dst_ty);
        const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
        const char* fn = is_f64 ? (suns ? "__floatuntidf" : "__floattidf") : (suns ? "__floatuntisf" : "__floattisf");
        const uint32_t save_mask = ((UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) |
                                    (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_R8) |
                                    (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10)) &
                                   ~(UINT32_C(1) << dst_reg);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, sbase, 0u, 0u, sdisp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, sbase, 0u, 0u, sdisp + 8));
        if (save_mask != 0u) wf_call_save_regs_cold(eng, save_mask);
        const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
        wf_emit_xmm_mov_gp_cold(eng, false, is_f64, 0u, dst_reg);
        if (save_mask != 0u) wf_call_restore_regs_cold(eng, save_mask);
        return wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }

    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, sbase, 0u, 0u, sdisp));
    const uint32_t dsz = wf_ty_size_log2(dst_ty);
    const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u || (dst_ty & BUSTER_WF_TY_PTR_MASK) != 0u;
    if (dsz == 0u) wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
    else if (dsz == 1u) wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
    else if (dsz == 2u) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
    return wf_val_pack(dst_reg, 0u, dst_ty, 0);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_binop_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lhs));
    const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));

    if (kind == WF_TOK_LAND || kind == WF_TOK_LOR)
    {
        const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
        const WfVal bl = wf_emit_cast_cold(eng, lhs, wf_ty_bool(), dst_reg);
        wf_emit_load_lval(eng, bl, dst_reg);
        const WfVal br = wf_emit_cast_cold(eng, rhs, wf_ty_bool(), tmp);
        wf_emit_load_lval(eng, br, tmp);
        wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_LAND ? WF_MOP_AND_RR : WF_MOP_OR_RR, 2u, dst_reg, tmp, 0u, 0u, 0));
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }

    const bool is_shift = (kind == WF_TOK_SHL || kind == WF_TOK_SHR);
    const uint32_t cty = is_shift ? lty : wf_ty_common(lty, rty);
    const bool is_uns = (cty & BUSTER_WF_TY_UNSIGNED) != 0u;

    if (!wf_ty_is_i128(lty)) lhs = wf_emit_i128_cast_cold(eng, lhs, cty, WF_REG_RAX);
    if (!is_shift && !wf_ty_is_i128(rty)) rhs = wf_emit_i128_cast_cold(eng, rhs, cty, WF_REG_RAX);

    const uint8_t lbase = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t ldisp = wf_val_disp(lhs);
    const bool is_cmp = ((uint32_t)(kind - WF_TOK_EQ) < 6u);
    const int32_t out_slot = is_cmp ? (eng->fn_next_slot -= 8) : wf_i128_alloc_temp_cold(eng);

    // Save 6 registers (48 bytes = 16-byte stack aligned for libgcc calls if needed!).
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RSI, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDI, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));

    // Load lhs into (RSI=lo, RDI=hi) first; RSI/RDI never alias expression registers!
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, lbase, 0u, 0u, ldisp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, lbase, 0u, 0u, ldisp + 8));

    if (is_shift)
    {
        if (wf_ty_is_i128(rty))
        {
            const uint8_t rbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, rbase, 0u, 0u, wf_val_disp(rhs)));
        }
        else
        {
            wf_emit_load_lval(eng, rhs, WF_REG_RCX);
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RAX, WF_REG_RSI, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RDX, WF_REG_RDI, 0u, 0u, 0));
        if (kind == WF_TOK_SHL)
        {
            static const uint8_t shl128[] = {
                0x48u, 0x0Fu, 0xA5u, 0xC2u,             // shld rdx, rax, cl
                0x48u, 0xD3u, 0xE0u,                    // shl  rax, cl
                0xF6u, 0xC1u, 0x40u,                    // test cl, 64
                0x48u, 0x0Fu, 0x45u, 0xD0u,             // cmovne rdx, rax
                0x41u, 0xBBu, 0x00u, 0x00u, 0x00u, 0x00u, // mov r11d, 0
                0x49u, 0x0Fu, 0x45u, 0xC3u,             // cmovne rax, r11
            };
            wf_emit_raw_cold(eng, shl128, (uint32_t)sizeof(shl128));
        }
        else if (is_uns)
        {
            static const uint8_t shr128[] = {
                0x48u, 0x0Fu, 0xADu, 0xD0u,             // shrd rax, rdx, cl
                0x48u, 0xD3u, 0xEAu,                    // shr  rdx, cl
                0xF6u, 0xC1u, 0x40u,                    // test cl, 64
                0x48u, 0x0Fu, 0x45u, 0xC2u,             // cmovne rax, rdx
                0x41u, 0xBBu, 0x00u, 0x00u, 0x00u, 0x00u, // mov r11d, 0
                0x49u, 0x0Fu, 0x45u, 0xD3u,             // cmovne rdx, r11
            };
            wf_emit_raw_cold(eng, shr128, (uint32_t)sizeof(shr128));
        }
        else
        {
            static const uint8_t sar128[] = {
                0x48u, 0x0Fu, 0xADu, 0xD0u,             // shrd rax, rdx, cl
                0x48u, 0xD3u, 0xFAu,                    // sar  rdx, cl
                0x49u, 0x89u, 0xD3u,                    // mov  r11, rdx
                0x49u, 0xC1u, 0xFBu, 0x3Fu,             // sar  r11, 63
                0xF6u, 0xC1u, 0x40u,                    // test cl, 64
                0x48u, 0x0Fu, 0x45u, 0xC2u,             // cmovne rax, rdx
                0x49u, 0x0Fu, 0x45u, 0xD3u,             // cmovne rdx, r11
            };
            wf_emit_raw_cold(eng, sar128, (uint32_t)sizeof(sar128));
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, out_slot + 8));
    }
    else
    {
        // Load rhs into (RCX=lo, R11=hi), guarding rbase == RCX!
        const uint8_t rbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
        const int32_t rdisp = wf_val_disp(rhs);
        if (rbase == WF_REG_RCX)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, rbase, 0u, 0u, rdisp + 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, rbase, 0u, 0u, rdisp));
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, rbase, 0u, 0u, rdisp));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, rbase, 0u, 0u, rdisp + 8));
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RAX, WF_REG_RSI, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RDX, WF_REG_RDI, 0u, 0u, 0));

        if (kind == WF_TOK_PLUS)
        {
            static const uint8_t add128[] = { 0x48u, 0x01u, 0xC8u, 0x4Cu, 0x11u, 0xDAu };
            wf_emit_raw_cold(eng, add128, (uint32_t)sizeof(add128));
        }
        else if (kind == WF_TOK_MINUS)
        {
            static const uint8_t sub128[] = { 0x48u, 0x29u, 0xC8u, 0x4Cu, 0x19u, 0xDAu };
            wf_emit_raw_cold(eng, sub128, (uint32_t)sizeof(sub128));
        }
        else if (kind == WF_TOK_STAR)
        {
            // RSI=lo1, RDI=hi1, RCX=lo2, R11=hi2 -> RDX:RAX = (lo1*lo2) + 2^64*(hi1*lo2 + lo1*hi2)
            static const uint8_t mul128[] = {
                0x48u, 0x0Fu, 0xAFu, 0xF9u, // imul rdi, rcx
                0x4Cu, 0x0Fu, 0xAFu, 0xDEu, // imul r11, rsi
                0x4Cu, 0x01u, 0xDFu,        // add  rdi, r11
                0x48u, 0x89u, 0xF0u,        // mov  rax, rsi
                0x48u, 0xF7u, 0xE1u,        // mul  rcx
                0x48u, 0x01u, 0xFAu,        // add  rdx, rdi
            };
            wf_emit_raw_cold(eng, mul128, (uint32_t)sizeof(mul128));
        }
        else if (kind == WF_TOK_AMP)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 0));
        }
        else if (kind == WF_TOK_BITOR)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 0));
        }
        else if (kind == WF_TOK_BITXOR)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 0));
        }
        else if (kind == WF_TOK_SLASH || kind == WF_TOK_PERCENT)
        {
            // Call __udivti3 / __divti3 / __umodti3 / __modti3 with (RDI=lo1, RSI=hi1, RDX=lo2, RCX=hi2)!
            // Preserve caller-saved expr regs R8, R9, R10 (+ dummy R11 for 16B align).
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RDI, WF_REG_RAX, 0u, 0u, 0)); // lo1
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RSI, WF_REG_RDX, 0u, 0u, 0)); // hi1
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RDX, WF_REG_RCX, 0u, 0u, 0)); // lo2
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RCX, WF_REG_R11, 0u, 0u, 0)); // hi2
            const char* fn = (kind == WF_TOK_SLASH) ? (is_uns ? "__udivti3" : "__divti3")
                                                    : (is_uns ? "__umodti3" : "__modti3");
            const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
        }
        else if (is_cmp)
        {
            if (kind == WF_TOK_EQ || kind == WF_TOK_NE)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RAX, WF_REG_RDX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, kind == WF_TOK_EQ ? WF_CC_E : WF_CC_NE, 0u, 0));
            }
            else if (kind == WF_TOK_LT || kind == WF_TOK_GE)
            {
                static const uint8_t sub_lr[] = { 0x48u, 0x29u, 0xC8u, 0x4Cu, 0x19u, 0xDAu }; // sub rax,rcx; sbb rdx,r11
                wf_emit_raw_cold(eng, sub_lr, (uint32_t)sizeof(sub_lr));
                const uint8_t cc = (kind == WF_TOK_LT) ? (is_uns ? WF_CC_B : WF_CC_L) : (is_uns ? WF_CC_AE : WF_CC_GE);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, cc, 0u, 0));
            }
            else
            {
                // GT (rhs < lhs) or LE (rhs >= lhs):
                static const uint8_t sub_rl[] = { 0x48u, 0x29u, 0xC1u, 0x49u, 0x19u, 0xD3u }; // sub rcx,rax; sbb r11,rdx
                wf_emit_raw_cold(eng, sub_rl, (uint32_t)sizeof(sub_rl));
                const uint8_t cc = (kind == WF_TOK_GT) ? (is_uns ? WF_CC_B : WF_CC_L) : (is_uns ? WF_CC_AE : WF_CC_GE);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, cc, 0u, 0));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot));
        }

        if (!is_cmp)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, out_slot + 8));
        }
    }

    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDI, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RSI, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));

    if (is_cmp)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, dst_reg, WF_REG_RBP, 0u, 0u, out_slot));
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, cty, out_slot);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_unary_cold(WfEngine* eng, uint8_t kind, WfVal rhs, uint8_t dst_reg)
{
    const uint32_t rty = wf_val_type(rhs);
    if (kind == WF_TOK_PLUS) return rhs;
    if (kind == WF_TOK_LNOT)
    {
        const uint8_t sbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
        const int32_t sdisp = wf_val_disp(rhs);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, sbase, 0u, 0u, sdisp + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, sbase, 0u, 0u, sdisp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, dst_reg, WF_REG_R11, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_E, 0u, 0));
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }

    const uint8_t sbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
    const int32_t sdisp = wf_val_disp(rhs);
    const bool is_incdec = (kind == WF_TOK_INC || kind == WF_TOK_DEC);
    const int32_t out_slot = is_incdec ? 0 : wf_i128_alloc_temp_cold(eng);

    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
    if (sbase == WF_REG_RAX)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, sbase, 0u, 0u, sdisp + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, sbase, 0u, 0u, sdisp + 8));
    }

    if (kind == WF_TOK_MINUS)
    {
        static const uint8_t neg128[] = { 0x48u, 0xF7u, 0xD8u, 0x48u, 0x83u, 0xD2u, 0x00u, 0x48u, 0xF7u, 0xDAu };
        wf_emit_raw_cold(eng, neg128, (uint32_t)sizeof(neg128));
    }
    else if (kind == WF_TOK_BITNOT)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
    }
    else if (kind == WF_TOK_INC)
    {
        static const uint8_t inc128[] = { 0x48u, 0x83u, 0xC0u, 0x01u, 0x48u, 0x83u, 0xD2u, 0x00u };
        wf_emit_raw_cold(eng, inc128, (uint32_t)sizeof(inc128));
    }
    else if (kind == WF_TOK_DEC)
    {
        static const uint8_t dec128[] = { 0x48u, 0x83u, 0xE8u, 0x01u, 0x48u, 0x83u, 0xDAu, 0x00u };
        wf_emit_raw_cold(eng, dec128, (uint32_t)sizeof(dec128));
    }

    if (is_incdec)
    {
        // Note: if sbase was RAX or RDX, reload sbase? Use R11 to hold sbase before modifying RAX/RDX!
        // Safer: store directly to temp slot, pop RDX/RAX, then copy temp slot -> [sbase+sdisp]!
        const int32_t tslot = wf_i128_alloc_temp_cold(eng);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, tslot));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, tslot + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
        wf_emit_i128_copy_cold(eng, sbase, sdisp, WF_REG_RBP, tslot);
        return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, tslot);
    }

    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, out_slot + 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, out_slot);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_post_incdec_cold(WfEngine* eng, WfVal lhs, bool is_inc)
{
    const uint32_t lty = wf_val_type(lhs);
    const uint8_t lbase = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t ldisp = wf_val_disp(lhs);
    const int32_t old_slot = wf_i128_alloc_temp_cold(eng);
    wf_emit_i128_copy_cold(eng, WF_REG_RBP, old_slot, lbase, ldisp);
    (void)wf_emit_i128_unary_cold(eng, is_inc ? WF_TOK_INC : WF_TOK_DEC, lhs, WF_REG_RAX);
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, lty, old_slot);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_assign_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs)
{
    const uint32_t lty = wf_val_type(lhs);
    const uint8_t lbase = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t ldisp = wf_val_disp(lhs);
    WfVal src = rhs;
    if (kind == WF_TOK_ASSIGN)
    {
        if (!wf_ty_is_i128(wf_val_type(rhs))) src = wf_emit_i128_cast_cold(eng, rhs, lty, WF_REG_RAX);
    }
    else
    {
        uint8_t bkind = WF_TOK_PLUS;
        if (kind == WF_TOK_ADD_ASSIGN) bkind = WF_TOK_PLUS;
        else if (kind == WF_TOK_SUB_ASSIGN) bkind = WF_TOK_MINUS;
        else if (kind == WF_TOK_MUL_ASSIGN) bkind = WF_TOK_STAR;
        else if (kind == WF_TOK_DIV_ASSIGN) bkind = WF_TOK_SLASH;
        else if (kind == WF_TOK_MOD_ASSIGN) bkind = WF_TOK_PERCENT;
        else if (kind == WF_TOK_AND_ASSIGN) bkind = WF_TOK_AMP;
        else if (kind == WF_TOK_OR_ASSIGN) bkind = WF_TOK_BITOR;
        else if (kind == WF_TOK_XOR_ASSIGN) bkind = WF_TOK_BITXOR;
        else if (kind == WF_TOK_SHL_ASSIGN) bkind = WF_TOK_SHL;
        else if (kind == WF_TOK_SHR_ASSIGN) bkind = WF_TOK_SHR;
        src = wf_emit_i128_binop_cold(eng, bkind, lhs, rhs, WF_REG_RAX);
    }
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    wf_emit_i128_copy_cold(eng, lbase, ldisp, sbase, wf_val_disp(src));
    return lhs;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    if (wf_ty_is_ldouble(dst_ty) && wf_ty_is_ldouble(src_ty)) return src;
    if (wf_ty_is_ldouble(dst_ty))
    {
        // Convert scalar (int/float/double) -> double -> 80-bit x87 long double on stack!
        const WfVal d64 = wf_emit_cast_cold(eng, src, wf_ty_float(true), WF_REG_RAX);
        wf_emit_load_lval(eng, d64, WF_REG_RAX);
        eng->fn_next_slot -= 8;
        const int32_t tmp8 = eng->fn_next_slot;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, tmp8));
        eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
        eng->fn_next_slot -= 16;
        const int32_t dslot = eng->fn_next_slot;
        // Zero upper 8 bytes padding then fldl [rbp+tmp8]; fstpt [rbp+dslot]!
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot + 8));
        wf_emit_x87_mem_cold(eng, 0xDDu, 0u, WF_REG_RBP, tmp8);  // fldl
        wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, dslot); // fstpt
        return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
    }
    // Convert 80-bit x87 long double -> double -> target type!
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    eng->fn_next_slot -= 8;
    const int32_t tmp8 = eng->fn_next_slot;
    wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, wf_val_disp(src)); // fldt
    wf_emit_x87_mem_cold(eng, 0xDDu, 3u, WF_REG_RBP, tmp8);        // fstpl
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, WF_REG_RBP, 0u, 0u, tmp8));
    const WfVal dval = wf_val_pack(dst_reg, 0u, wf_ty_float(true), 0);
    if (wf_ty_is_f64(dst_ty)) return dval;
    return wf_emit_cast_cold(eng, dval, dst_ty, dst_reg);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_neg_cold(WfEngine* eng, WfVal src)
{
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    const int32_t dslot = eng->fn_next_slot;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot + 8));
    wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, wf_val_disp(src)); // fldt
    static const uint8_t fchs[2] = { 0xD9u, 0xE0u };
    wf_emit_raw_cold(eng, fchs, 2u);
    wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, dslot);       // fstpt
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_binop_cold(WfEngine* eng, uint8_t tok_op, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    if (!wf_ty_is_ldouble(wf_val_type(lhs))) lhs = wf_emit_ldouble_cast_cold(eng, lhs, wf_ty_ldouble(), WF_REG_RAX);
    if (!wf_ty_is_ldouble(wf_val_type(rhs))) rhs = wf_emit_ldouble_cast_cold(eng, rhs, wf_ty_ldouble(), WF_REG_RCX);
    const uint8_t lbase = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const uint8_t rbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
    if (tok_op == WF_TOK_EQ || tok_op == WF_TOK_NE || tok_op == WF_TOK_LT || tok_op == WF_TOK_LE || tok_op == WF_TOK_GT || tok_op == WF_TOK_GE)
    {
        const bool swap = (tok_op == WF_TOK_LT || tok_op == WF_TOK_LE);
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, swap ? lbase : rbase, swap ? wf_val_disp(lhs) : wf_val_disp(rhs));
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, swap ? rbase : lbase, swap ? wf_val_disp(rhs) : wf_val_disp(lhs));
        static const uint8_t cmp_pop[4] = { 0xDFu, 0xE9u, 0xDDu, 0xD8u }; // fucomip st(0), st(1); fstp st(0)
        wf_emit_raw_cold(eng, cmp_pop, 4u);
        uint8_t b[16];
        uint32_t n = 0u;
        const uint8_t rex_d = (uint8_t)(0x40u | ((dst_reg >> 3) & 1u));
        const uint8_t rm_d = (uint8_t)(0xC0u | (dst_reg & 7u));
        if (tok_op == WF_TOK_GT || tok_op == WF_TOK_LT) { b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x97u; b[n++] = rm_d; }
        else if (tok_op == WF_TOK_GE || tok_op == WF_TOK_LE) { b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x93u; b[n++] = rm_d; }
        else if (tok_op == WF_TOK_EQ)
        {
            b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x94u; b[n++] = rm_d;
            b[n++] = 0x41u; b[n++] = 0x0Fu; b[n++] = 0x9Bu; b[n++] = 0xC3u;
            b[n++] = (uint8_t)(0x44u | ((dst_reg >> 3) & 1u)); b[n++] = 0x20u; b[n++] = (uint8_t)(0xD8u | (dst_reg & 7u));
        }
        else
        {
            b[n++] = rex_d; b[n++] = 0x0Fu; b[n++] = 0x95u; b[n++] = rm_d;
            b[n++] = 0x41u; b[n++] = 0x0Fu; b[n++] = 0x9Au; b[n++] = 0xC3u;
            b[n++] = (uint8_t)(0x44u | ((dst_reg >> 3) & 1u)); b[n++] = 0x08u; b[n++] = (uint8_t)(0xD8u | (dst_reg & 7u));
        }
        wf_emit_raw_cold(eng, b, n);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    const int32_t dslot = eng->fn_next_slot;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot + 8));
    wf_emit_x87_mem_cold(eng, 0xDBu, 5u, lbase, wf_val_disp(lhs)); // st(1) = lhs
    wf_emit_x87_mem_cold(eng, 0xDBu, 5u, rbase, wf_val_disp(rhs)); // st(0) = rhs
    uint8_t xop[2] = { 0xDEu, 0xC1u }; // faddp st(1), st(0)
    if (tok_op == WF_TOK_MINUS || tok_op == WF_TOK_SUB_ASSIGN) xop[1] = 0xE9u;      // fsubp st(1), st(0) = st(1)-st(0)
    else if (tok_op == WF_TOK_STAR || tok_op == WF_TOK_MUL_ASSIGN) xop[1] = 0xC9u;  // fmulp
    else if (tok_op == WF_TOK_SLASH || tok_op == WF_TOK_DIV_ASSIGN) xop[1] = 0xF9u; // fdivp st(1), st(0) = st(1)/st(0)
    wf_emit_raw_cold(eng, xop, 2u);
    wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, dslot);
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
}

// General C17 value conversion (loads value into dst_reg if needed and applies exact cast semantics).
BUSTER_WF_PRESERVE_WARM
static WfVal wf_emit_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    if ((dst_ty & BUSTER_WF_TY_VOID) != 0u && (dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        return wf_val_pack(dst_reg, 0u, wf_ty_void(), 0);
    }
    if ((dst_ty & BUSTER_WF_TY_STRUCT) != 0u && (dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        return src;
    }
    if (wf_ty_is_ldouble(dst_ty) || wf_ty_is_ldouble(src_ty))
    {
        return wf_emit_ldouble_cast_cold(eng, src, dst_ty, dst_reg);
    }
    if (wf_ty_is_i128(dst_ty) || wf_ty_is_i128(src_ty))
    {
        return wf_emit_i128_cast_cold(eng, src, dst_ty, dst_reg);
    }

    // Constant folding for integer -> integer / _Bool casts!
    if (wf_val_is_imm(src) && !wf_ty_is_float(src_ty) && !wf_ty_is_float(dst_ty))
    {
        int64_t v = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? (int64_t)(uint64_t)(uint32_t)wf_val_disp(src)
                                                           : (int64_t)wf_val_disp(src);
        if (wf_ty_is_bool(dst_ty)) v = v != 0 ? 1 : 0;
        else if ((dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
        {
            const uint32_t dsz = dst_ty & 3u;
            const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
            if (dsz == 0u) v = duns ? (int64_t)(uint8_t)v : (int64_t)(int8_t)v;
            else if (dsz == 1u) v = duns ? (int64_t)(uint16_t)v : (int64_t)(int16_t)v;
            else if (dsz == 2u) v = duns ? (int64_t)(uint32_t)v : (int64_t)(int32_t)v;
        }
        if (v >= INT32_MIN && v <= INT32_MAX)
        {
            return wf_val_pack(0u, BUSTER_WF_VAL_IMM, dst_ty, (int32_t)v);
        }
        wf_emit_movabs_i64_cold(eng, dst_reg, (uint64_t)v);
        return wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }

    uint8_t sreg = dst_reg;
    if ((src & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
    {
        sreg = wf_val_reg(src);
    }
    else
    {
        if (wf_ty_is_bitfield(wf_val_type(src))) wf_emit_bitfield_load_cold(eng, src, dst_reg);
        else wf_emit_load_lval_slow(eng, src, dst_reg);
        sreg = dst_reg;
    }

    if (wf_ty_is_float(dst_ty) || wf_ty_is_float(src_ty))
    {
        wf_emit_fp_conv_cold(eng, dst_ty, src_ty, dst_reg, sreg);
        return wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }

    if (wf_ty_is_bool(dst_ty))
    {
        const uint32_t ssz = wf_ty_size_log2(src_ty);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, ssz < 2u ? 2u : ssz, sreg, sreg, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_NE, 0u, 0));
        return wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }

    const uint32_t dsz = wf_ty_size_log2(dst_ty);
    const uint32_t ssz = wf_ty_size_log2(src_ty);
    const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u || (dst_ty & BUSTER_WF_TY_PTR_MASK) != 0u;
    const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u || (src_ty & BUSTER_WF_TY_PTR_MASK) != 0u;

    if (dsz == 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, dst_reg, sreg, 0u, 0u, 0));
    }
    else if (dsz == 1u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, dst_reg, sreg, 0u, 0u, 0));
    }
    else if (dsz == 2u)
    {
        if (sreg != dst_reg || ssz == 3u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, sreg, 0u, 0u, 0));
        }
    }
    else
    {
        // Target is 64-bit integer or pointer!
        if (ssz == 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, suns ? 2u : 3u, dst_reg, sreg, 0u, 0u, 0));
        }
        else if (ssz == 1u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, suns ? 2u : 3u, dst_reg, sreg, 0u, 0u, 0));
        }
        else if (ssz == 2u)
        {
            if (suns) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, sreg, 0u, 0u, 0));
            else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, dst_reg, sreg, 0u, 0u, 0));
        }
        else if (sreg != dst_reg)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, sreg, 0u, 0u, 0));
        }
    }
    return wf_val_pack(dst_reg, 0u, dst_ty, 0);
}

// ---------------------------------------------------------------------------
// 3. Attributes, __asm__ Symbol Rename, WfArrayInfo, WfFnSig, offsetof, _Generic
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_COLD
static void wf_skip_attr_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_align)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t p = *pos_io;
    while (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_KW_EXTENSION || k == WF_TOK_KW_COMPLEX || k == WF_TOK_KW_NORETURN || k == WF_TOK_KW_THREAD_LOCAL)
        {
            p += 1u;
            continue;
        }
        if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                const uint8_t pd = pdepths[p];
                const uint32_t inner_s = p + 1u;
                p = wf_find_rparen_depth(tile->rparen_mask, pdepths, inner_s, limit, pd);
                if (out_align != NULL && k == WF_TOK_KW_ALIGNAS && inner_s < p)
                {
                    uint32_t ap = inner_s;
                    uint32_t aty = 0u;
                    if (wf_parse_type_flat(eng, &ap, p, &aty)) *out_align = wf_type_align(eng, aty);
                    else
                    {
                        const int64_t av = wf_eval_const_expr_cold(eng, inner_s, p, &ap);
                        if (av > 0) *out_align = (uint32_t)av;
                    }
                }
                if (p < limit && kinds[p] == WF_TOK_RPAREN) p += 1u;
            }
            continue;
        }
        break;
    }
    *pos_io = p;
}

BUSTER_WF_PRESERVE_COLD
static void wf_parse_asm_rename_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t ident_id)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t p = *pos_io;
    if (p >= limit || kinds[p] != WF_TOK_KW_ASM) return;
    p += 1u;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint8_t pd = pdepths[p];
        p += 1u;
        const uint32_t end_p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p, limit, pd);
        if (ident_id != 0u && ident_id < BUSTER_WF_MAX_IDENTS)
        {
            const uint32_t soff = eng->str_pool_used;
            uint32_t total = 0u;
            while (p < end_p)
            {
                if (kinds[p] == WF_TOK_STR)
                {
                    const uint32_t d = datas[p];
                    const uint32_t tl = tile->tok_len[p];
                    const uint32_t rl = tl < 255u ? tl : (uint32_t)(wf_scan_string(eng->src, d, eng->src_arena_cap) - d);
                    const uint32_t slen = rl >= 2u ? rl - 2u : 0u;
                    if (soff + total + slen + 2u <= eng->str_pool_cap)
                    {
                        total += wf_unescape_str_cold(eng->src + d + 1u, slen, eng->str_pool + soff + total);
                    }
                }
                p += 1u;
            }
            if (total > 0u && soff + total + 1u <= eng->str_pool_cap)
            {
                eng->str_pool[soff + total] = 0;
                eng->str_pool_used = soff + total + 1u;
                eng->ident_asm_off[ident_id] = soff;
                const uint32_t si = eng->ident_sym_idx[ident_id];
                if (si != 0u) eng->syms[si].name_off = soff;
            }
        }
        p = end_p < limit ? end_p + 1u : limit;
    }
    *pos_io = p;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_make_array_type_cold(WfEngine* eng, uint32_t elem_ty, uint32_t elem_count)
{
    const uint32_t elem_sz = wf_type_byte_size(eng, elem_ty);
    const uint32_t total = elem_sz * elem_count;
    // Dedup existing identical WfArrayInfo so repeated local arrays reuse IDs!
    uint32_t aid = 0u;
    for (uint32_t i = 2u; i <= eng->arr_count; i += 1u)
    {
        if (eng->arr_info[i].elem_type == elem_ty && eng->arr_info[i].elem_count == elem_count &&
            eng->arr_info[i].elem_stride == elem_sz)
        {
            aid = i;
            break;
        }
    }
    if (aid == 0u && eng->arr_count + 1u < 2047u)
    {
        aid = ++eng->arr_count;
        eng->arr_info[aid] = (WfArrayInfo){
            .total_bytes = total,
            .elem_stride = elem_sz,
            .elem_type = elem_ty,
            .elem_count = elem_count,
        };
    }
    const bool is_simple_scalar = (elem_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK)) == 0u;
    if (is_simple_scalar)
    {
        const uint32_t plog = elem_ty & 3u;
        const uint32_t puns = (elem_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? BUSTER_WF_TY_PUNSIGNED : 0u;
        const uint32_t pflt = elem_ty & BUSTER_WF_TY_FLOAT;
        return 3u | BUSTER_WF_TY_UNSIGNED | pflt | (1u << BUSTER_WF_TY_PTR_SHIFT) | BUSTER_WF_TY_ARRAY |
               ((aid & 0x7ffu) << BUSTER_WF_TY_ID_SHIFT) | (plog << BUSTER_WF_TY_PELEM_SHIFT) | puns;
    }
    // Multi-dim array, array of pointers, or array of structs -> tag BUSTER_WF_TY_COMPLEX_ARR so indexing uses arr_info!
    return 3u | BUSTER_WF_TY_UNSIGNED | (1u << BUSTER_WF_TY_PTR_SHIFT) | BUSTER_WF_TY_ARRAY |
           BUSTER_WF_TY_COMPLEX_ARR | ((aid & 0x7ffu) << BUSTER_WF_TY_ID_SHIFT);
}

static inline uint32_t wf_ty_deref_ext(const WfEngine* eng, uint32_t t)
{
    const uint32_t aid = wf_ty_arr_id(t);
    if (__builtin_expect(aid != 0u && (t & BUSTER_WF_TY_COMPLEX_ARR) != 0u && aid <= eng->arr_count, 0))
    {
        if ((t & BUSTER_WF_TY_ARRAY) != 0u) return eng->arr_info[aid].elem_type;
        // Pointer-to-array T (*p)[N]: dereferencing yields array T[N]!
        return t | BUSTER_WF_TY_ARRAY;
    }
    return wf_ty_deref(t);
}

static inline uint32_t wf_ty_decay_array(const WfEngine* eng, uint32_t t)
{
    if ((t & BUSTER_WF_TY_ARRAY) == 0u) return t;
    const uint32_t aid = wf_ty_arr_id(t);
    if (aid != 0u && aid <= eng->arr_count)
    {
        const uint32_t et = eng->arr_info[aid].elem_type;
        if ((et & BUSTER_WF_TY_ARRAY) != 0u) return (et & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
        return wf_ty_ptr(et, 0u);
    }
    return t & ~BUSTER_WF_TY_ARRAY;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_register_fn_sig_cold(WfEngine* eng, const uint32_t* param_types, uint32_t nparams, bool is_variadic, uint32_t ret_type, bool* out_needs_full)
{
    bool full = is_variadic || nparams > 6u || wf_ty_is_float(ret_type) || wf_ty_is_bool(ret_type) ||
                wf_ty_is_i128(ret_type) || wf_ty_is_ldouble(ret_type) ||
                ((ret_type & BUSTER_WF_TY_STRUCT) != 0u && (ret_type & BUSTER_WF_TY_PTR_MASK) == 0u);
    if (!full)
    {
        for (uint32_t i = 0u; i < nparams; i += 1u)
        {
            const uint32_t pt = param_types[i];
            if (wf_ty_is_float(pt) || wf_ty_is_bool(pt) || wf_ty_is_i128(pt) || wf_ty_is_ldouble(pt) ||
                ((pt & BUSTER_WF_TY_STRUCT) != 0u && (pt & BUSTER_WF_TY_PTR_MASK) == 0u))
            {
                full = true;
                break;
            }
        }
    }
    *out_needs_full = full;
    if ((!full && nparams == 0u) || eng->fn_sig_count + 1u >= BUSTER_WF_MAX_FN_SIGS) return 0u;
    const uint32_t idx = ++eng->fn_sig_count;
    WfFnSig* const sig = &eng->fn_sigs[idx];
    sig->nparams = (uint8_t)(nparams < BUSTER_WF_MAX_PARAMS ? nparams : BUSTER_WF_MAX_PARAMS);
    sig->is_variadic = is_variadic;
    for (uint32_t i = 0u; i < sig->nparams; i += 1u) sig->param_types[i] = param_types[i];
    return idx;
}

BUSTER_WF_PRESERVE_COLD
static int64_t wf_eval_offsetof_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    p += 1u; // skip __builtin_offsetof
    int64_t total_off = 0;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint8_t pd = pdepths[p];
        const uint32_t end_p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, limit, pd);
        p += 1u;
        uint32_t cur_ty = 0u;
        (void)wf_parse_type_flat(eng, &p, end_p, &cur_ty);
        if (p < end_p && kinds[p] == WF_TOK_COMMA) p += 1u;
        while (p < end_p)
        {
            if (kinds[p] == WF_TOK_DOT) { p += 1u; continue; }
            if (kinds[p] == WF_TOK_IDENT && (cur_ty & BUSTER_WF_TY_STRUCT) != 0u)
            {
                const uint32_t sid = (cur_ty & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                const WfVal mf = wf_member_lookup(eng, sid, datas[p++]);
                total_off += (int64_t)wf_val_disp(mf);
                cur_ty = wf_val_type(mf);
                continue;
            }
            if (kinds[p] == WF_TOK_LBRACKET)
            {
                p += 1u;
                const int64_t idx = wf_eval_const_expr_cold(eng, p, end_p, &p);
                if (p < end_p && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                const uint32_t elem_ty = wf_ty_deref_ext(eng, cur_ty);
                total_off += idx * (int64_t)wf_type_byte_size(eng, elem_ty);
                cur_ty = elem_ty;
                continue;
            }
            p += 1u;
        }
        p = end_p < limit ? end_p + 1u : limit;
    }
    if (out_next != NULL) *out_next = p;
    return total_off;
}

// Extra type metadata bits (stored in eng->ident_ty_extra[] and eng->last_ty_extra):
//   bit 0 (1): pointee is const (e.g. `const char *`, `const int *`)
//   bit 1 (2): explicit `signed` specifier (distinguishes `signed char` from plain `char`)
//   bit 2 (4): `long long` (distinguishes `long long` from `long`)
//   bit 3 (8): top-level `const` (stripped by C17 lvalue conversion in _Generic controlling expr)

static uint32_t wf_infer_generic_type_cold(WfEngine* eng, uint32_t s, uint32_t e, uint8_t* out_ex, bool* out_fnptr)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    *out_ex = 0u;
    *out_fnptr = false;

    while (s + 1u < e && kinds[s] == WF_TOK_LPAREN && kinds[e - 1u] == WF_TOK_RPAREN)
    {
        // Only strip outer parens if they wrap the entire expression.
        uint32_t d = 1u;
        uint32_t q = s + 1u;
        while (q < e - 1u && d > 0u)
        {
            if (kinds[q] == WF_TOK_LPAREN) d += 1u;
            else if (kinds[q] == WF_TOK_RPAREN) d -= 1u;
            q += 1u;
        }
        if (d > 0u) { s += 1u; e -= 1u; }
        else break;
    }

    uint32_t best_ty = wf_ty_scalar(2u, false);
    uint8_t best_ex = 0u;
    bool have = false;
    bool saw_binop = false;

    // Scan top-level operands & operators for usual arithmetic conversions / single-atom type!
    uint32_t i = s;
    while (i < e)
    {
        const uint8_t k = kinds[i];
        uint32_t aty = wf_ty_scalar(2u, false);
        uint8_t aex = 0u;
        bool is_atom = false;
        if (k == WF_TOK_INT || k == WF_TOK_CHAR)
        {
            aty = wf_ty_scalar(2u, false);
            is_atom = true;
            i += 1u;
        }
        else if (k == WF_TOK_INT64)
        {
            const uint32_t iid = datas[i++];
            aty = iid < eng->i64_count ? eng->i64_type[iid] : wf_ty_scalar(3u, false);
            aex = (iid < eng->i64_count && eng->i64_is_ll[iid] != 0u) ? 4u : 0u;
            is_atom = true;
        }
        else if (k == WF_TOK_FLOAT)
        {
            const uint32_t fid = datas[i++];
            aty = wf_ty_float(!(fid < eng->f64_count && eng->f64_is_f32[fid] != 0u));
            is_atom = true;
        }
        else if (k == WF_TOK_STR)
        {
            // C17 6.4.5: string literal has type `char[N]`, decays to non-const `char *` in _Generic!
            aty = wf_ty_ptr(wf_ty_scalar(0u, false), 0u);
            is_atom = true;
            while (i < e && kinds[i] == WF_TOK_STR) i += 1u;
        }
        else if (k == WF_TOK_IDENT)
        {
            const uint32_t id = datas[i++];
            const WfBind b = eng->binds[id];
            const uint32_t sk = wf_bind_sym_kind(b);
            if (sk == WF_SYM_FUNC)
            {
                // Function designator decays to function pointer!
                aty = wf_ty_fnptr(wf_val_type(b));
                if (!have && i == e) *out_fnptr = true;
                is_atom = true;
            }
            else
            {
                aty = wf_val_type(b);
                // C17 6.5.1.1p2: lvalue conversion strips top-level const (bit 3), keeps pointee const (bit 0)!
                const uint8_t raw_ex = eng->ident_ty_extra[id];
                aex = (uint8_t)(raw_ex & ~8u);
                if ((aty & BUSTER_WF_TY_ARRAY) != 0u)
                {
                    if ((raw_ex & 8u) != 0u) aex |= 1u;
                    aty = wf_ty_ptr(wf_ty_deref_ext(eng, aty), 0u);
                }
                if (wf_ty_is_fnptr(aty) && !have && i == e) *out_fnptr = true;
                is_atom = true;
            }
        }
        else if (k == WF_TOK_LPAREN && i + 1u < e && wf_can_start_type(eng, kinds[i + 1u], datas[i + 1u]))
        {
            uint32_t cty = 0u;
            const uint32_t cn = wf_parse_type_name_cold(eng, i + 1u, e, &cty);
            if (cn != 0u)
            {
                *out_ex = (uint8_t)(eng->last_ty_extra & ~8u);
                *out_fnptr = wf_ty_is_fnptr(cty);
                return cty;
            }
            i += 1u;
        }
        else
        {
            if (k >= WF_TOK_LOR && k <= WF_TOK_PERCENT) saw_binop = true;
            i += 1u;
        }

        if (is_atom)
        {
            if (!have)
            {
                best_ty = aty;
                best_ex = aex;
                have = true;
            }
            else if (saw_binop)
            {
                const uint32_t merged = wf_ty_common(best_ty, aty);
                if (merged == aty && aty != best_ty) best_ex = aex;
                else if (merged == best_ty && aty == best_ty) best_ex |= (uint8_t)(aex & 4u);
                best_ty = merged;
            }
        }
    }
    *out_ex = best_ex;
    return best_ty;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_generic_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint8_t dst_reg, uint32_t outer_live, uint32_t* out_next)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    p += 1u; // skip _Generic
    if (p >= limit || kinds[p] != WF_TOK_LPAREN)
    {
        if (out_next != NULL) *out_next = p;
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }
    const uint8_t pd = pdepths[p];
    const uint32_t end_p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, limit, pd);
    const uint32_t ctrl_s = p + 1u;
    uint32_t q = ctrl_s;
    while (q < end_p && !(kinds[q] == WF_TOK_COMMA && pdepths[q] == pd)) q += 1u;
    const uint32_t ctrl_e = q;
    if (q < end_p) q += 1u;

    uint8_t ctrl_ex = 0u;
    bool ctrl_fnptr = false;
    const uint32_t ctrl_ty = wf_infer_generic_type_cold(eng, ctrl_s, ctrl_e, &ctrl_ex, &ctrl_fnptr);
    const bool ctrl_is_ptr = (ctrl_ty & BUSTER_WF_TY_PTR_MASK) != 0u;
    const bool ctrl_is_char = (!ctrl_is_ptr && (ctrl_ty & BUSTER_WF_TY_STRUCT) == 0u && !wf_ty_is_float(ctrl_ty) && !wf_ty_is_bool(ctrl_ty) && (ctrl_ty & 3u) == 0u) ||
                              (ctrl_is_ptr && ((ctrl_ty >> BUSTER_WF_TY_PELEM_SHIFT) & 3u) == 0u && (ctrl_ty & BUSTER_WF_TY_STRUCT) == 0u);

    uint32_t match_s = 0u, match_e = 0u;
    uint32_t def_s = 0u, def_e = 0u;
    uint32_t first_s = 0u, first_e = 0u;
    while (q < end_p)
    {
        const uint32_t ts = q;
        const bool is_def = (kinds[q] == WF_TOK_KW_DEFAULT);
        while (q < end_p && !(kinds[q] == WF_TOK_COLON && pdepths[q] == pd)) q += 1u;
        const uint32_t te = q;
        if (q < end_p) q += 1u;
        const uint32_t es = q;
        while (q < end_p && !(kinds[q] == WF_TOK_COMMA && pdepths[q] == pd)) q += 1u;
        const uint32_t ee = q;
        if (q < end_p) q += 1u;

        if (is_def)
        {
            def_s = es;
            def_e = ee;
        }
        else if (match_e == 0u && te > ts)
        {
            uint32_t aty = 0u;
            uint32_t tp = ts;
            eng->last_ty_extra = 0u;
            if (wf_parse_type(eng, &tp, te, &aty, NULL, NULL, NULL))
            {
                uint8_t aex = eng->last_ty_extra;
                bool a_fnptr = wf_ty_is_fnptr(aty);
                // Handle abstract array / function-pointer suffix in association type-name (e.g. `int[4]`, `int (*)(int)`):
                if (tp < te && kinds[tp] == WF_TOK_LPAREN)
                {
                    uint32_t k2 = tp + 1u;
                    bool has_star = false;
                    while (k2 < te && kinds[k2] != WF_TOK_RPAREN)
                    {
                        if (kinds[k2] == WF_TOK_STAR) has_star = true;
                        k2 += 1u;
                    }
                    if (has_star && k2 + 1u < te && kinds[k2 + 1u] == WF_TOK_LPAREN)
                    {
                        aty = wf_ty_fnptr(aty);
                        a_fnptr = true;
                    }
                }
                else if (tp < te && kinds[tp] == WF_TOK_LBRACKET)
                {
                    aty = wf_make_array_type_cold(eng, aty, 1u);
                }

                // Top-level const in association NEVER matches lvalue-converted controlling expression!
                bool eq = ((aex & 8u) == 0u) && ((aty & BUSTER_WF_TY_ARRAY) == 0u);
                if (eq)
                {
                    if (ctrl_fnptr || a_fnptr)
                    {
                        eq = (ctrl_fnptr && a_fnptr);
                    }
                    else if ((ctrl_ty & BUSTER_WF_TY_STRUCT) != 0u || (aty & BUSTER_WF_TY_STRUCT) != 0u)
                    {
                        eq = (ctrl_ty == aty) && (((ctrl_ex ^ aex) & 1u) == 0u);
                    }
                    else if (ctrl_ty != aty)
                    {
                        eq = false;
                    }
                    else
                    {
                        // Pointee const must match for pointers:
                        if (ctrl_is_ptr && (((ctrl_ex ^ aex) & 1u) != 0u)) eq = false;
                        // `signed char` vs plain `char` must match:
                        if (ctrl_is_char && (ctrl_ty & BUSTER_WF_TY_UNSIGNED) == 0u && (((ctrl_ex ^ aex) & 2u) != 0u)) eq = false;
                        // `long` vs `long long` must match for 64-bit integer types:
                        if (!ctrl_is_ptr && !wf_ty_is_float(ctrl_ty) && (ctrl_ty & 3u) == 3u && (((ctrl_ex ^ aex) & 4u) != 0u)) eq = false;
                    }
                }
                if (eq)
                {
                    match_s = es;
                    match_e = ee;
                }
            }
        }
        if (first_s == 0u && ee > es) { first_s = es; first_e = ee; }
    }
    if (out_next != NULL) *out_next = end_p < limit ? end_p + 1u : limit;
    const uint32_t pick_s = match_e > match_s ? match_s : (def_e > def_s ? def_s : first_s);
    const uint32_t pick_e = match_e > match_s ? match_e : (def_e > def_s ? def_e : first_e);
    if (pick_e > pick_s)
    {
        return wf_lower_expr_complex(eng, pick_s, pick_e, dst_reg, outer_live);
    }
    return wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
}

// ---------------------------------------------------------------------------
// 4. SysV x86-64 Variadic Prologue & __builtin_va_{start,arg,copy}
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_COLD
static void wf_emit_va_prologue_cold(WfEngine* eng)
{
    // Align fn_next_slot down to 16B and allocate 176B register save area (6 GP * 8 + 8 XMM * 16).
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 176;
    const int32_t save = eng->fn_next_slot;
    eng->fn_va_save_slot = save;
    static const uint8_t gp_args[6] = { WF_REG_RDI, WF_REG_RSI, WF_REG_RDX, WF_REG_RCX, WF_REG_R8, WF_REG_R9 };
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, gp_args[i], WF_REG_RBP, 0u, 0u, save + (int32_t)(i * 8u)));
    }
    // test al, al; jz +64 (8 * 8-byte `movsd [rbp+disp32], xmm0..7`)
    static const uint8_t skip_xmm[4] = { 0x84u, 0xC0u, 0x74u, 0x40u };
    wf_emit_raw_cold(eng, skip_xmm, 4u);
    for (uint32_t x = 0u; x < 8u; x += 1u)
    {
        wf_emit_xmm_mem_cold(eng, true, true, (uint8_t)x, WF_REG_RBP, save + 48 + (int32_t)(x * 16u));
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_va_start_cold(WfEngine* eng, WfVal ap_val)
{
    wf_emit_load_lval(eng, ap_val, WF_REG_R11);
    const uint32_t gp_off = (uint32_t)eng->fn_n_gp_params * 8u;
    const uint32_t fp_off = 48u + (uint32_t)eng->fn_n_fp_params * 16u;
    const int32_t ovf_disp = 16 + (int32_t)eng->fn_n_stack_params * 8;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)gp_off));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)fp_off));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 4));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, ovf_disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eng->fn_va_save_slot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 16));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_va_copy_cold(WfEngine* eng, WfVal dst_val, WfVal src_val)
{
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_load_lval(eng, src_val, WF_REG_RAX);
    wf_emit_load_lval(eng, dst_val, WF_REG_R11);
    wf_emit_rep_movsb_cold(eng, WF_REG_R11, 0, WF_REG_RAX, 0, 24u);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_va_arg_cold(WfEngine* eng, WfVal ap_val, uint32_t arg_ty, uint8_t dst_reg)
{
    const bool is_fp = wf_ty_is_float(arg_ty);
    const bool is_ld = wf_ty_is_ldouble(arg_ty);
    const bool is_st = ((arg_ty & BUSTER_WF_TY_STRUCT) != 0u && (arg_ty & BUSTER_WF_TY_PTR_MASK) == 0u) || wf_ty_is_i128(arg_ty) || is_ld;
    const uint32_t sz = wf_type_byte_size(eng, arg_ty);
    const uint32_t al = wf_type_align(eng, arg_ty);
    const bool stack_only = is_ld || wf_ty_is_x87_struct(eng, arg_ty) || (is_st && sz > 16u);
    const uint32_t lbl_ovf = eng->label_count++;
    const uint32_t lbl_done = eng->label_count++;

    const uint8_t ap_reg = (dst_reg == WF_REG_R11) ? WF_REG_RCX : dst_reg;
    wf_emit_load_lval(eng, ap_val, ap_reg);

    if (!stack_only)
    {
        const int32_t off_field = is_fp ? 4 : 0;
        const int32_t step = is_fp ? 16 : (int32_t)((sz + 7u) & ~7u);
        const int32_t limit = is_fp ? 176 : 48;
        const int32_t max_ok = limit - step;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R11, ap_reg, 0u, 0u, off_field));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RI, 2u, WF_REG_R11, 0u, 0u, 0u, max_ok));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_A, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ovf));
        // Reg save area path:
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 2u, WF_REG_R11, 0u, 0u, 0u, step));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_R11, ap_reg, 0u, 0u, off_field));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 2u, WF_REG_R11, 0u, 0u, 0u, step));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_MEM, 3u, WF_REG_R11, ap_reg, 0u, 0u, 16));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
    }

    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ovf));
    const int32_t ovf_step = (int32_t)((sz + 7u) & ~7u);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, ap_reg, 0u, 0u, 8));
    if (al >= 16u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R11, 0u, 0u, 0u, 15));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 3u, WF_REG_R11, 0u, 0u, 0u, -16));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R11, 0u, 0u, 0u, ovf_step));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, ap_reg, 0u, 0u, 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_R11, 0u, 0u, 0u, ovf_step));

    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
    if (is_st)
    {
        const int32_t st_sz = (int32_t)((sz + 7u) & ~7u);
        if (st_sz >= 16) eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
        eng->fn_next_slot -= st_sz;
        const int32_t slot = eng->fn_next_slot;
        wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot, WF_REG_R11, 0, sz);
        return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, arg_ty, slot);
    }
    uint32_t lsz = 2u;
    const uint32_t lop = wf_load_op_for_type(arg_ty, &lsz);
    wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, WF_REG_R11, 0u, 0u, 0));
    return wf_val_pack(dst_reg, 0u, arg_ty, 0);
}

// ---------------------------------------------------------------------------
// 5. Full C17 SysV x86-64 Call Emitter (Direct, Indirect, >6 Args, FP, Struct, Variadic)
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_WARM
static WfVal wf_emit_call_full_cold(
    WfEngine* eng, uint32_t fn_id, uint32_t lparen_pos, uint32_t rparen_pos,
    uint8_t dst_reg, uint32_t outer_live, WfVal indirect_callee, bool is_indirect)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const pdepths = tile->paren_depth;

    uint32_t arg_s[BUSTER_WF_MAX_PARAMS];
    uint32_t arg_e[BUSTER_WF_MAX_PARAMS];
    uint32_t nargs = 0u;
    const uint8_t arg_pd = pdepths[lparen_pos];
    uint32_t astart = lparen_pos + 1u;
    if (astart < rparen_pos)
    {
        const uint32_t end_w = (rparen_pos + 63u) >> 6;
        uint32_t w = astart >> 6;
        uint64_t bits = tile->comma_mask[w] & (~UINT64_C(0) << (astart & 63u));
        bool scan_done = false;
        while (!scan_done)
        {
            while (bits != 0u)
            {
                const uint32_t cm = (w << 6) + (uint32_t)__builtin_ctzll(bits);
                if (cm >= rparen_pos || nargs >= BUSTER_WF_MAX_PARAMS)
                {
                    scan_done = true;
                    break;
                }
                if (pdepths[cm] == arg_pd)
                {
                    arg_s[nargs] = astart;
                    arg_e[nargs] = cm;
                    nargs += 1u;
                    astart = cm + 1u;
                }
                bits &= bits - 1u;
            }
            if (!scan_done)
            {
                w += 1u;
                if (w >= end_w) scan_done = true;
                else bits = tile->comma_mask[w];
            }
        }
        if (astart < rparen_pos && nargs < BUSTER_WF_MAX_PARAMS)
        {
            arg_s[nargs] = astart;
            arg_e[nargs] = rparen_pos;
            nargs += 1u;
        }
    }

    const WfBind fb = !is_indirect ? eng->binds[fn_id] : 0u;
    const uint32_t sig_idx = !is_indirect && wf_bind_sym_kind(fb) == WF_SYM_FUNC ? wf_bind_fn_sig(fb) : 0u;
    const WfFnSig* const sig = (sig_idx != 0u && sig_idx <= eng->fn_sig_count) ? &eng->fn_sigs[sig_idx] : NULL;
    const uint32_t cal_ty = is_indirect ? wf_val_type(indirect_callee) : 0u;
    const uint32_t rty = is_indirect
                             ? (wf_ty_fnptr_ret_is_fnptr(cal_ty)
                                    ? wf_ty_fnptr(wf_ty_scalar(2u, false))
                                    : ((cal_ty & BUSTER_WF_TY_PTR_MASK) != 0u
                                           ? wf_ty_deref(cal_ty & ~BUSTER_WF_TY_VOID)
                                           : wf_ty_scalar(2u, false)))
                             : (wf_bind_sym_kind(fb) == WF_SYM_FUNC ? wf_val_type(fb) : wf_ty_scalar(2u, false));
    const bool ret_is_ld = wf_ty_is_ldouble(rty);
    const bool ret_is_struct = ((rty & BUSTER_WF_TY_STRUCT) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u) || wf_ty_is_i128(rty) || ret_is_ld;
    const bool ret_is_x87 = ret_is_ld || (ret_is_struct && wf_ty_is_x87_struct(eng, rty));
    const uint32_t ret_st_sz = ret_is_struct ? wf_type_byte_size(eng, rty) : 0u;
    const bool use_sret = ret_is_struct && !ret_is_x87 && ret_st_sz > 16u;

    int32_t ret_slot = 0;
    if (ret_is_struct)
    {
        eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
        eng->fn_next_slot -= (int32_t)((ret_st_sz + 15u) & ~15u);
        ret_slot = eng->fn_next_slot;
    }

    const uint32_t save_mask = outer_live & ~(UINT32_C(1) << dst_reg);
    if (save_mask != 0u) wf_call_save_regs_cold(eng, save_mask);

    // Evaluate indirect callee first into a dedicated temp stack slot so evaluating args never clobbers it!
    int32_t fn_ptr_slot = 0;
    if (is_indirect)
    {
        eng->fn_next_slot -= 8;
        fn_ptr_slot = eng->fn_next_slot;
        wf_emit_load_lval(eng, indirect_callee, WF_REG_RAX);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, fn_ptr_slot));
    }

    // Evaluate every argument into its own stack temp slot (zero register conflicts across nested calls!).
    int32_t arg_slots[BUSTER_WF_MAX_PARAMS];
    uint32_t arg_tys[BUSTER_WF_MAX_PARAMS];
    uint32_t arg_szs[BUSTER_WF_MAX_PARAMS];
    for (uint32_t a = 0u; a < nargs; a += 1u)
    {
        WfVal av = wf_lower_expr_slice(eng, arg_s[a], arg_e[a], WF_REG_RAX);
        uint32_t aty = wf_ty_strip_bitfield(wf_val_type(av));
        // Convert to declared parameter type if known, or apply C17 default variadic promotion (float -> double)!
        if (sig != NULL && a < sig->nparams)
        {
            const uint32_t pty = sig->param_types[a];
            const bool p_st = (pty & BUSTER_WF_TY_STRUCT) != 0u && (pty & BUSTER_WF_TY_PTR_MASK) == 0u;
            const bool a_st = (aty & BUSTER_WF_TY_STRUCT) != 0u && (aty & BUSTER_WF_TY_PTR_MASK) == 0u;
            if (!p_st && !a_st && pty != aty &&
                (wf_ty_is_float(pty) || wf_ty_is_float(aty) || wf_ty_is_ldouble(pty) || wf_ty_is_ldouble(aty) ||
                 wf_ty_is_bool(pty) || wf_ty_is_i128(pty) || wf_ty_is_i128(aty) ||
                 (wf_ty_size_log2(pty) == 3u && wf_ty_size_log2(aty) < 3u) ||
                 wf_ty_size_log2(pty) < 2u))
            {
                av = wf_emit_cast_cold(eng, av, pty, WF_REG_RAX);
                aty = pty;
            }
        }
        else if (sig == NULL && !is_indirect && wf_bind_sym_kind(fb) == WF_SYM_FUNC && (wf_ty_is_float(aty) || wf_ty_is_ldouble(aty)))
        {
            // Known fast-path non-variadic GP int/ptr function called with float/double arg -> convert to int!
            av = wf_emit_cast_cold(eng, av, wf_ty_scalar(2u, false), WF_REG_RAX);
            aty = wf_ty_scalar(2u, false);
        }
        else if (wf_ty_is_float(aty) && !wf_ty_is_f64(aty))
        {
            // Variadic/unprototyped float promotes to double in C17!
            av = wf_emit_cast_cold(eng, av, wf_ty_float(true), WF_REG_RAX);
            aty = wf_ty_float(true);
        }

        const bool is_st = ((aty & BUSTER_WF_TY_STRUCT) != 0u && (aty & BUSTER_WF_TY_PTR_MASK) == 0u) || wf_ty_is_i128(aty) || wf_ty_is_ldouble(aty);
        if (is_st)
        {
            const uint32_t ssz = wf_type_byte_size(eng, aty);
            const uint32_t alloc_sz = (ssz + 7u) & ~7u;
            if (alloc_sz >= 16u) eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
            eng->fn_next_slot -= (int32_t)(alloc_sz > 0u ? alloc_sz : 8u);
            arg_slots[a] = eng->fn_next_slot;
            arg_tys[a] = aty;
            arg_szs[a] = ssz;
            const uint8_t sbase = wf_val_is_stack(av) ? WF_REG_RBP : wf_val_reg(av);
            wf_emit_rep_movsb_cold(eng, WF_REG_RBP, arg_slots[a], sbase, wf_val_disp(av), ssz);
        }
        else
        {
            wf_emit_load_lval(eng, av, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            arg_slots[a] = eng->fn_next_slot;
            arg_tys[a] = aty;
            arg_szs[a] = 8u;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, arg_slots[a]));
        }
    }

    // Assign SysV x86-64 argument locations (GP regs 0..5, XMM regs 0..7, and stack qwords):
    static const uint8_t gp_regs[6] = { WF_REG_RDI, WF_REG_RSI, WF_REG_RDX, WF_REG_RCX, WF_REG_R8, WF_REG_R9 };
    uint32_t n_gp = use_sret ? 1u : 0u;
    uint32_t n_fp = 0u;
    uint32_t stack_qwords = 0u;
    uint8_t arg_cls[BUSTER_WF_MAX_PARAMS]; // 0=GP1, 1=GP2, 2=XMM, 3=STACK
    uint8_t arg_loc[BUSTER_WF_MAX_PARAMS];
    for (uint32_t a = 0u; a < nargs; a += 1u)
    {
        const uint32_t aty = arg_tys[a];
        const bool is_ld = wf_ty_is_ldouble(aty);
        const bool is_st = ((aty & BUSTER_WF_TY_STRUCT) != 0u && (aty & BUSTER_WF_TY_PTR_MASK) == 0u) || wf_ty_is_i128(aty) || is_ld;
        if (wf_ty_is_float(aty))
        {
            if (n_fp < 8u) { arg_cls[a] = 2u; arg_loc[a] = (uint8_t)n_fp++; }
            else { arg_cls[a] = 3u; arg_loc[a] = (uint8_t)stack_qwords; stack_qwords += 1u; }
        }
        else if (is_ld || (is_st && wf_ty_is_x87_struct(eng, aty)))
        {
            stack_qwords = (stack_qwords + 1u) & ~1u;
            arg_cls[a] = 3u;
            arg_loc[a] = (uint8_t)stack_qwords;
            stack_qwords += 2u;
        }
        else if (is_st)
        {
            const uint32_t qws = (arg_szs[a] + 7u) >> 3;
            if (arg_szs[a] <= 8u && n_gp < 6u) { arg_cls[a] = 0u; arg_loc[a] = (uint8_t)n_gp++; }
            else if (arg_szs[a] <= 16u && n_gp + 2u <= 6u) { arg_cls[a] = 1u; arg_loc[a] = (uint8_t)n_gp; n_gp += 2u; }
            else
            {
                if (wf_type_align(eng, aty) >= 16u) stack_qwords = (stack_qwords + 1u) & ~1u;
                arg_cls[a] = 3u;
                arg_loc[a] = (uint8_t)stack_qwords;
                stack_qwords += (qws > 0u ? qws : 1u);
            }
        }
        else
        {
            if (n_gp < 6u) { arg_cls[a] = 0u; arg_loc[a] = (uint8_t)n_gp++; }
            else { arg_cls[a] = 3u; arg_loc[a] = (uint8_t)stack_qwords; stack_qwords += 1u; }
        }
    }

    // Reserve 16-byte-aligned outgoing stack argument area if any stack args exist!
    const uint32_t stack_bytes = ((stack_qwords * 8u) + 15u) & ~15u;
    if (stack_bytes != 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, (int32_t)stack_bytes));
        for (uint32_t a = 0u; a < nargs; a += 1u)
        {
            if (arg_cls[a] != 3u) continue;
            const int32_t dst_off = (int32_t)arg_loc[a] * 8;
            const uint32_t aty = arg_tys[a];
            const bool is_st = ((aty & BUSTER_WF_TY_STRUCT) != 0u && (aty & BUSTER_WF_TY_PTR_MASK) == 0u) || wf_ty_is_i128(aty) || wf_ty_is_ldouble(aty);
            if (is_st)
            {
                wf_emit_rep_movsb_cold(eng, WF_REG_RSP, dst_off, WF_REG_RBP, arg_slots[a], arg_szs[a]);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, arg_slots[a]));
                // Store [rsp + dst_off] via raw SIB encoding (rsp needs SIB 0x24!)
                uint8_t st[8] = { 0x48u, 0x89u, 0x84u, 0x24u, 0, 0, 0, 0 };
                memcpy(st + 4, &dst_off, 4u);
                wf_emit_raw_cold(eng, st, 8u);
            }
        }
    }

    // Load GP & XMM argument registers:
    if (use_sret)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, ret_slot));
    }
    for (uint32_t a = 0u; a < nargs; a += 1u)
    {
        if (arg_cls[a] == 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, gp_regs[arg_loc[a]], WF_REG_RBP, 0u, 0u, arg_slots[a]));
        }
        else if (arg_cls[a] == 1u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, gp_regs[arg_loc[a]], WF_REG_RBP, 0u, 0u, arg_slots[a]));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, gp_regs[arg_loc[a] + 1u], WF_REG_RBP, 0u, 0u, arg_slots[a] + 8));
        }
        else if (arg_cls[a] == 2u)
        {
            wf_emit_xmm_mem_cold(eng, false, wf_ty_is_f64(arg_tys[a]), arg_loc[a], WF_REG_RBP, arg_slots[a]);
        }
    }

    // Always set al = n_fp (mandatory for SysV variadic calls like printf / sqlite3_mprintf!).
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)n_fp));

    if (is_indirect)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, fn_ptr_slot));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REG, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
    }
    else
    {
        uint32_t sym_idx = eng->ident_sym_idx[fn_id];
        if (sym_idx == 0u) sym_idx = wf_intern_undef_sym_cold(eng, fn_id);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
    }

    if (stack_bytes != 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, (int32_t)stack_bytes));
    }

    if (ret_is_struct)
    {
        if (ret_is_x87)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, ret_slot + 8));
            wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, ret_slot); // fstpt
        }
        else if (!use_sret)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, ret_slot));
            if (ret_st_sz > 8u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, ret_slot + 8));
            }
        }
        if (save_mask != 0u) wf_call_restore_regs_cold(eng, save_mask);
        return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, ret_slot);
    }

    uint8_t out_r = WF_REG_RAX;
    if (wf_ty_is_float(rty))
    {
        wf_emit_xmm_mov_gp_cold(eng, false, wf_ty_is_f64(rty), 0u, dst_reg);
        out_r = dst_reg;
    }
    else if (dst_reg != WF_REG_RAX)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
        out_r = dst_reg;
    }
    if (save_mask != 0u) wf_call_restore_regs_cold(eng, save_mask);
    return wf_val_pack(out_r, 0u, rty, 0);
}

#endif
