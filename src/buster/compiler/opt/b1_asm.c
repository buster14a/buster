// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// B1 SSA IR lowering for extended GNU inline assembly (#6802 LEA, #6803 multi-instruction templates).
// Shares wf_asm_ext_parse_cold and wf_asm_ext_alloc_regs_cold with -O0 (lower_asm.c).
#pragma once

// Reads the raw unescaped template string (preserving '\n') and validates clobbers from the asm token slice [p, end).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_asm_raw_and_clobs_cold(WfEngine* eng, uint32_t p, uint32_t end, char raw[512], uint32_t* out_tlen, uint16_t* out_clob_mask,
                                           uint32_t* out_clob_flags)
{
    const uint8_t* const kinds = eng->tok_kind;
    uint32_t q = p + 1u;
    const uint32_t len = wf_unescape_adj_str_cold(eng, &q, end, (uint8_t*)raw, 511u);
    raw[len] = 0;
    *out_tlen = len;
    uint32_t colons = 0u;
    uint32_t depth = 0u;
    uint32_t clob_s = end - 1u;
    bool ok = kinds[p + 1u] == WF_TOK_STR && len < 511u;
    while (ok && q + 1u < end)
    {
        if (kinds[q] == WF_TOK_LPAREN)
        {
            depth += 1u;
        }
        else if (kinds[q] == WF_TOK_RPAREN)
        {
            depth = depth > 0u ? depth - 1u : 0u;
        }
        else if (kinds[q] == WF_TOK_COLON && depth == 0u)
        {
            colons += 1u;
            if (colons == 3u)
            {
                clob_s = q + 1u;
                break;
            }
        }
        q += 1u;
    }
    if (ok)
    {
        ok = wf_asm_ext_parse_clobbers_cold(eng, kinds, clob_s, end - 1u, out_clob_mask, out_clob_flags);
    }
    return ok;
}

// Checks whether any operand expression names a B1 bound register variable (e.g. `register long r10 __asm__("r10")`).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_asm_has_bound_var_cold(const WfB1FnCtx* fc, const WfAsmOp* ops, uint32_t n_ops)
{
    bool has = false;
    for (uint32_t i = 0u; !has && i < n_ops && fc->bound_count != 0u; i += 1u)
    {
        uint8_t kind = 0u;
        const uint32_t id = wf_empty_asm_ident_cold(fc->eng, &ops[i], &kind);
        if (id != 0u && id < fc->mc->ident_cap && (fc->mc->loc_fast[id].aux & BUSTER_WF_B1_LOC_HAS_VAR) != 0u)
        {
            const uint32_t vid = fc->mc->loc_fast[id].var_id;
            for (uint32_t k = 0u; !has && k < fc->bound_count; k += 1u)
            {
                has = fc->bound_var[k] == vid;
            }
        }
    }
    return has;
}

// Extracts width W (0..2 -> zero-extended i32, 3 -> i64) from 64-bit SSA value VAL64.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_read_w_cold(WfB1FnCtx* fc, uint32_t val64, uint8_t w)
{
    uint32_t result = val64;
    if (w < 3u)
    {
        result = wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I32, val64);
        if (w == 0u)
        {
            result = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I32, result, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0xFFu));
        }
        else if (w == 1u)
        {
            result = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I32, result, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0xFFFFu));
        }
    }
    return result;
}

// Writes RESULT (i32 for w<=2, i64 for w==3) into 64-bit register slot OLD64 with exact x86-64 partial-register rules.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_write_w_cold(WfB1FnCtx* fc, uint32_t old64, uint32_t res, uint8_t w)
{
    uint32_t out64 = res;
    if (w == 2u)
    {
        out64 = wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, res);
    }
    else if (w == 1u || w == 0u)
    {
        const uint64_t mask = w == 0u ? UINT64_C(0xFF) : UINT64_C(0xFFFF);
        const uint32_t low = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I64, wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, res),
                                            wf_b1_emit_iconst(fc, WF_IR_TY_I64, mask));
        const uint32_t hi = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I64, old64, wf_b1_emit_iconst(fc, WF_IR_TY_I64, ~mask));
        out64 = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64, hi, low);
    }
    return out64;
}

// Loads a memory operand at width W (0..2 -> zero-extended i32, 3 -> i64) with IR memory flags FLAGS.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_load_mem_w_cold(WfB1FnCtx* fc, uint32_t addr, uint8_t w, uint16_t flags)
{
    const uint8_t lty = w == 0u ? WF_IR_TY_I8 : (w == 1u ? WF_IR_TY_I16 : (w == 2u ? WF_IR_TY_I32 : WF_IR_TY_I64));
    uint32_t val = wf_b1_emit_load(fc, lty, flags, addr, 0u, wf_ir_meta_pack(1u, 0u));
    if (w < 2u && wf_b1_ok(fc))
    {
        val = wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I32, val);
    }
    return val;
}

// Stores VAL (i32 for w<=2, i64 for w==3) to memory operand ADDR at width W with IR memory flags FLAGS.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_aext_store_mem_w_cold(WfB1FnCtx* fc, uint32_t addr, uint32_t val, uint8_t w, uint16_t flags)
{
    uint32_t sv = val;
    if (w == 0u)
    {
        sv = wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I8, val);
    }
    else if (w == 1u)
    {
        sv = wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I16, val);
    }
    (void)wf_b1_emit_store(fc, flags, addr, sv, 0u, wf_ir_meta_pack(1u, 0u));
}

// Sign-extends low (8<<w) bits of VAL (i32 for w<3, i64 for w==3) to IR type of DST_W (i32 for dst_w<3, i64 for dst_w==3).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_sext_w_cold(WfB1FnCtx* fc, uint32_t val, uint8_t src_w, uint8_t dst_w)
{
    uint32_t res = val;
    if (src_w == 0u)
    {
        res = wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I8, res);
    }
    else if (src_w == 1u)
    {
        res = wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I16, res);
    }
    const uint8_t dty = dst_w == 3u ? WF_IR_TY_I64 : WF_IR_TY_I32;
    if (src_w < 2u || (src_w == 2u && dst_w == 3u))
    {
        res = wf_b1_emit_op1(fc, WF_IR_OP_SEXT, dty, res);
    }
    return res;
}

// Masks VAL to low (8<<W) bits in its IR type (i32 for w<=2, i64 for w==3).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_mask_w_cold(WfB1FnCtx* fc, uint32_t val, uint8_t w)
{
    uint32_t res = val;
    if (w == 0u)
    {
        res = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I32, res, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0xFFu));
    }
    else if (w == 1u)
    {
        res = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I32, res, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0xFFFFu));
    }
    return res;
}

// Evaluates x86-64 condition code CC (0x0..0xF) after OP (ADD/SUB/AND/OR/XOR/NEG) at width W, returning i32 0 or 1.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_flag_cold(WfB1FnCtx* fc, uint8_t op, uint8_t w, uint32_t lhs, uint32_t rhs, uint32_t res, uint8_t cc)
{
    const uint8_t ir_ty = w == 3u ? WF_IR_TY_I64 : WF_IR_TY_I32;
    const uint64_t sbit = UINT64_C(1) << ((8u << w) - 1u);
    const uint32_t zero = wf_b1_emit_iconst(fc, ir_ty, 0u);
    const uint32_t sbit_c = wf_b1_emit_iconst(fc, ir_ty, sbit);
    const uint32_t lm = wf_sink_aext_mask_w_cold(fc, lhs, w);
    const uint32_t rm = wf_sink_aext_mask_w_cold(fc, rhs, w);
    const uint32_t ym = wf_sink_aext_mask_w_cold(fc, res, w);
    const uint8_t base = cc & 0xEu;
    const bool is_logic = op == WF_AEXT_OP_AND || op == WF_AEXT_OP_OR || op == WF_AEXT_OP_XOR;
    uint32_t bit = BUSTER_WF_IR_VAL_NONE;

    if (base == 0x0u || base == 0xCu || base == 0xEu)
    {
        uint32_t of = BUSTER_WF_IR_VAL_NONE;
        if (is_logic)
        {
            of = wf_b1_emit_iconst(fc, WF_IR_TY_I1, 0u);
        }
        else if (op == WF_AEXT_OP_NEG)
        {
            of = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, lm, sbit_c);
        }
        else
        {
            const bool is_sub = op == WF_AEXT_OP_SUB;
            const uint32_t x0 = wf_b1_emit_op2(fc, WF_IR_OP_XOR, ir_ty, is_sub ? lm : ym, is_sub ? rm : lm);
            const uint32_t x1 = wf_b1_emit_op2(fc, WF_IR_OP_XOR, ir_ty, is_sub ? lm : ym, is_sub ? ym : rm);
            const uint32_t ov = wf_b1_emit_op2(fc, WF_IR_OP_AND, ir_ty, wf_b1_emit_op2(fc, WF_IR_OP_AND, ir_ty, x0, x1), sbit_c);
            of = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, ov, zero);
        }
        if (base == 0x0u)
        {
            bit = of;
        }
        else
        {
            const uint32_t sf = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, wf_b1_emit_op2(fc, WF_IR_OP_AND, ir_ty, ym, sbit_c), zero);
            bit = wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I1, sf, of);
            if (base == 0xEu)
            {
                const uint32_t zf = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, ym, zero);
                bit = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I1, zf, bit);
            }
        }
    }
    else if (base == 0x2u || base == 0x6u)
    {
        uint32_t cf = BUSTER_WF_IR_VAL_NONE;
        if (is_logic)
        {
            cf = wf_b1_emit_iconst(fc, WF_IR_TY_I1, 0u);
        }
        else if (op == WF_AEXT_OP_NEG)
        {
            cf = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, lm, zero);
        }
        else
        {
            cf = op == WF_AEXT_OP_SUB ? wf_b1_emit_icmp(fc, WF_IR_ICMP_ULT, lm, rm) : wf_b1_emit_icmp(fc, WF_IR_ICMP_ULT, ym, lm);
        }
        bit = cf;
        if (base == 0x6u)
        {
            const uint32_t zf = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, ym, zero);
            bit = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I1, cf, zf);
        }
    }
    else if (base == 0x4u)
    {
        bit = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, ym, zero);
    }
    else if (base == 0x8u)
    {
        bit = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, wf_b1_emit_op2(fc, WF_IR_OP_AND, ir_ty, ym, sbit_c), zero);
    }
    else
    {
        const uint32_t lo = ir_ty == WF_IR_TY_I64 ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I32, ym) : ym;
        const uint32_t hi = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, WF_IR_TY_I32, lo, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 4u));
        const uint32_t nib = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I32, wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I32, lo, hi),
                                            wf_b1_emit_iconst(fc, WF_IR_TY_I32, 15u));
        const uint32_t sh = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, WF_IR_TY_I32, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0x9669u), nib);
        const uint32_t par = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I32, sh, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 1u));
        bit = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, par, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0u));
    }
    if ((cc & 1u) != 0u && wf_b1_ok(fc))
    {
        bit = wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I1, bit, wf_b1_emit_iconst(fc, WF_IR_TY_I1, 1u));
    }
    return wf_b1_ok(fc) ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I32, bit) : BUSTER_WF_IR_VAL_NONE;
}

// Resolves the address of memory operand V in B1, spilling a non-stack-homed SSA variable to a temporary slot (shared by vid).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_mem_addr_cold(WfB1FnCtx* fc, WfB1Val v, bool init_store, uint16_t flags, uint32_t* ssa_vids, uint32_t* ssa_slots,
                                           bool* ssa_inited, uint32_t* ssa_count, bool* out_is_temp)
{
    uint32_t addr = wf_sink_asm_address_cold(fc, v);
    *out_is_temp = false;
    if (addr == BUSTER_WF_IR_VAL_NONE && wf_b1_v_kind(v) == WF_B1_V_VAR && !wf_ty_is_bitfield(v.wf_ty))
    {
        const uint32_t vid = wf_b1_v_id(v);
        uint32_t idx = *ssa_count;
        for (uint32_t k = 0u; idx == *ssa_count && k < *ssa_count; k += 1u)
        {
            if (ssa_vids[k] == vid)
            {
                idx = k;
            }
        }
        const uint32_t ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(v.wf_ty));
        if (idx == *ssa_count)
        {
            const uint32_t sz = wf_type_byte_size(fc->eng, ty);
            ssa_vids[idx] = vid;
            ssa_slots[idx] = wf_opt_ssa_emit_stack(fc->ssa, sz < 8u ? 8u : sz, 8u);
            ssa_inited[idx] = false;
            *ssa_count += 1u;
        }
        if (init_store && !ssa_inited[idx] && wf_b1_ok(fc))
        {
            const WfB1Val dst = wf_b1_v_make_addr(WF_B1_V_ADDR, ssa_slots[idx], 0, ty, 0u, flags);
            (void)wf_b1_store_to_lval(fc, dst, v);
            ssa_inited[idx] = true;
        }
        addr = ssa_slots[idx];
        *out_is_temp = true;
    }
    return addr;
}

// Reads a source argument ARG at width W into an IR value (i32 for w<=2, i64 for w==3).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_eval_arg_cold(WfB1FnCtx* fc, const WfAsmExtArg* arg, uint8_t w, const uint32_t* reg_val, const uint32_t* mem_addr,
                                           const uint16_t* mem_flags)
{
    const uint8_t ir_ty = w == 3u ? WF_IR_TY_I64 : WF_IR_TY_I32;
    uint32_t val = BUSTER_WF_IR_VAL_NONE;
    if (arg->kind == WF_AEXT_ARG_IMM)
    {
        const uint64_t uimm = w == 3u ? (uint64_t)arg->imm : (uint64_t)(uint32_t)(int32_t)arg->imm;
        val = wf_b1_emit_iconst(fc, ir_ty, uimm);
    }
    else if (arg->kind == WF_AEXT_ARG_MEM)
    {
        val = wf_sink_aext_load_mem_w_cold(fc, mem_addr[arg->op_idx], w, mem_flags[arg->op_idx]);
    }
    else if (arg->kind == WF_AEXT_ARG_CL)
    {
        val = wf_sink_aext_read_w_cold(fc, reg_val[arg->op_idx], 0u);
    }
    else
    {
        val = wf_sink_aext_read_w_cold(fc, reg_val[arg->op_idx], w);
    }
    return val;
}

// Lowers a validated extended asm statement in B1 (#6802 LEA, #6803 multi-instruction integer templates).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_ext_asm_cold(WfB1SinkCtx* sink, uint32_t p, uint32_t end, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, bool is_volatile)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    char raw[512];
    uint32_t tlen = 0u;
    uint16_t clob_mask = 0u;
    uint32_t clob_flags = 0u;
    WfAsmExtPlan plan;
    bool fits = !wf_sink_asm_has_bound_var_cold(fc, ops, n_ops) &&
                wf_sink_asm_raw_and_clobs_cold(eng, p, end, raw, &tlen, &clob_mask, &clob_flags) &&
                wf_asm_ext_parse_cold(eng, raw, tlen, ops, n_outs, n_ops, clob_mask, clob_flags, &plan);

    if (fits)
    {
        const uint32_t u64_ty = wf_ty_scalar(3u, true);
        WfB1Val v[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t reg_val[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t mem_addr[BUSTER_WF_AEXT_MAX_OPS];
        uint16_t mem_flags[BUSTER_WF_AEXT_MAX_OPS];
        bool mem_temp[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t flag_val[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t ssa_vids[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t ssa_slots[BUSTER_WF_AEXT_MAX_OPS];
        bool ssa_inited[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t ssa_count = 0u;
        for (uint32_t i = 0u; i < BUSTER_WF_AEXT_MAX_OPS; i += 1u)
        {
            v[i] = wf_b1_v_none();
            reg_val[i] = BUSTER_WF_IR_VAL_NONE;
            mem_addr[i] = BUSTER_WF_IR_VAL_NONE;
            mem_flags[i] = 0u;
            mem_temp[i] = false;
            flag_val[i] = BUSTER_WF_IR_VAL_NONE;
            ssa_vids[i] = 0u;
            ssa_slots[i] = BUSTER_WF_IR_VAL_NONE;
            ssa_inited[i] = false;
        }

        // 1. Evaluate outputs' lvalues in order; materialize +r inputs and =m/+m addresses.
        for (uint32_t i = 0u; fits && i < n_outs && wf_b1_ok(fc); i += 1u)
        {
            v[i] = wf_sink_asm_expr_cold(sink, &ops[i]);
            const uint8_t vk = wf_b1_v_kind(v[i]);
            const bool is_plain = vk == WF_B1_V_VAR || vk == WF_B1_V_ADDR || vk == WF_B1_V_SYM;
            const bool is_bf = vk == WF_B1_V_BF_ADDR || vk == WF_B1_V_BF_SYM || vk == WF_B1_V_BF_VAR;
            fits = plan.op[i].is_flag ? (is_plain || is_bf) : is_plain;
            if (fits && plan.op[i].kind == WF_AEXT_KIND_MEM)
            {
                const uint16_t raw_mfl = (uint16_t)(wf_b1_v_access(v[i]) | wf_b1_opt_mfl_fast(fc->opt, wf_b1_v_opt_ty(v[i])));
                fits = (raw_mfl & BUSTER_WF_IR_F_MO_MASK) == 0u && !plan.op[i].is_atomic;
                if (fits)
                {
                    const bool op_vol = (raw_mfl & BUSTER_WF_IR_F_VOLATILE) != 0u || plan.op[i].is_volatile || is_volatile;
                    mem_flags[i] = op_vol ? BUSTER_WF_IR_F_VOLATILE : 0u;
                    mem_addr[i] = wf_sink_aext_mem_addr_cold(fc, v[i], ops[i].is_rw, mem_flags[i], ssa_vids, ssa_slots, ssa_inited, &ssa_count, &mem_temp[i]);
                    fits = mem_addr[i] != BUSTER_WF_IR_VAL_NONE;
                }
            }
            else if (fits && plan.op[i].kind == WF_AEXT_KIND_REG)
            {
                if (ops[i].is_rw)
                {
                    reg_val[i] = wf_b1_materialize_rval(fc, wf_sink_asm_moved_cold(fc, v[i], u64_ty));
                }
                else
                {
                    reg_val[i] = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u);
                }
            }
        }

        // 2. Evaluate inputs in order.
        for (uint32_t j = n_outs; fits && j < n_ops && wf_b1_ok(fc); j += 1u)
        {
            if (plan.op[j].kind == WF_AEXT_KIND_IMM)
            {
                continue;
            }
            v[j] = wf_sink_asm_expr_cold(sink, &ops[j]);
            if (wf_b1_ok(fc) && plan.op[j].kind == WF_AEXT_KIND_MEM)
            {
                const uint16_t raw_mfl = (uint16_t)(wf_b1_v_access(v[j]) | wf_b1_opt_mfl_fast(fc->opt, wf_b1_v_opt_ty(v[j])));
                fits = (raw_mfl & BUSTER_WF_IR_F_MO_MASK) == 0u && !plan.op[j].is_atomic;
                if (fits)
                {
                    const bool op_vol = (raw_mfl & BUSTER_WF_IR_F_VOLATILE) != 0u || plan.op[j].is_volatile || is_volatile;
                    mem_flags[j] = op_vol ? BUSTER_WF_IR_F_VOLATILE : 0u;
                    mem_addr[j] = wf_sink_aext_mem_addr_cold(fc, v[j], true, mem_flags[j], ssa_vids, ssa_slots, ssa_inited, &ssa_count, &mem_temp[j]);
                    fits = mem_addr[j] != BUSTER_WF_IR_VAL_NONE;
                }
            }
            else if (wf_b1_ok(fc) && plan.op[j].kind == WF_AEXT_KIND_REG)
            {
                const uint32_t target = plan.op[j].tied ? plan.op[j].tie : j;
                reg_val[target] = wf_b1_materialize_rval(fc, wf_sink_asm_moved_cold(fc, v[j], u64_ty));
                if (!plan.op[j].tied && plan.op[j].fixed_reg != BUSTER_WF_AEXT_NO_REG)
                {
                    for (uint32_t i = 0u; i < n_outs; i += 1u)
                    {
                        if (plan.op[i].kind == WF_AEXT_KIND_REG && plan.op[i].fixed_reg == plan.op[j].fixed_reg && !ops[i].is_rw && !plan.op[i].has_tie_in)
                        {
                            reg_val[i] = reg_val[j];
                        }
                    }
                }
            }
        }

        // 3. Emit leading barrier when volatile or memory-clobbered with memory operands.
        if (fits && (is_volatile || (clob_flags & BUSTER_WF_AEXT_CLOB_MEM) != 0u) && wf_b1_ok(fc))
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_INLINE_ASM, WF_IR_TY_VOID, BUSTER_WF_IR_F_VOLATILE,
                                     BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        }

        // 4. Lower every instruction in order.
        uint32_t last_lhs = BUSTER_WF_IR_VAL_NONE;
        uint32_t last_rhs = BUSTER_WF_IR_VAL_NONE;
        uint32_t last_res = BUSTER_WF_IR_VAL_NONE;
        uint8_t last_op = WF_AEXT_OP_NONE;
        uint8_t last_w = 0u;
        for (uint32_t k = 0u; fits && k < plan.n_insns && wf_b1_ok(fc); k += 1u)
        {
            const WfAsmExtInsn* const insn = &plan.insn[k];
            const uint8_t op = insn->op;
            const uint8_t w = insn->width;
            const uint8_t ir_ty = w == 3u ? WF_IR_TY_I64 : WF_IR_TY_I32;
            const uint8_t dst = insn->dst.op_idx;
            const bool dst_mem = insn->dst.kind == WF_AEXT_ARG_MEM;
            uint32_t res = BUSTER_WF_IR_VAL_NONE;

            if (op == WF_AEXT_OP_LEA)
            {
                uint32_t addr64 = BUSTER_WF_IR_VAL_NONE;
                if (insn->src.kind == WF_AEXT_ARG_MEM)
                {
                    addr64 = wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, mem_addr[insn->src.op_idx]);
                }
                else
                {
                    const uint8_t aw = insn->src.addr_width;
                    const uint8_t a_ty = aw == 2u ? WF_IR_TY_I32 : WF_IR_TY_I64;
                    uint32_t sum = BUSTER_WF_IR_VAL_NONE;
                    if (insn->src.has_base)
                    {
                        sum = wf_sink_aext_read_w_cold(fc, reg_val[insn->src.base_op], aw);
                    }
                    if (insn->src.has_index)
                    {
                        uint32_t iv = wf_sink_aext_read_w_cold(fc, reg_val[insn->src.index_op], aw);
                        if (insn->src.scale_log2 != 0u)
                        {
                            iv = wf_b1_emit_op2(fc, WF_IR_OP_SHL, a_ty, iv, wf_b1_emit_iconst(fc, a_ty, insn->src.scale_log2));
                        }
                        sum = sum != BUSTER_WF_IR_VAL_NONE ? wf_b1_emit_op2(fc, WF_IR_OP_ADD, a_ty, sum, iv) : iv;
                    }
                    if (insn->src.has_disp || sum == BUSTER_WF_IR_VAL_NONE)
                    {
                        const uint64_t udisp = aw == 2u ? (uint64_t)(uint32_t)(int32_t)insn->src.imm : (uint64_t)insn->src.imm;
                        const uint32_t dv = wf_b1_emit_iconst(fc, a_ty, udisp);
                        sum = sum != BUSTER_WF_IR_VAL_NONE ? wf_b1_emit_op2(fc, WF_IR_OP_ADD, a_ty, sum, dv) : dv;
                    }
                    addr64 = aw == 2u ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, sum) : sum;
                }
                res = w < 3u ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I32, addr64) : addr64;
            }
            else if (op == WF_AEXT_OP_MOV)
            {
                res = wf_sink_aext_eval_arg_cold(fc, &insn->src, w, reg_val, mem_addr, mem_flags);
            }
            else if (op == WF_AEXT_OP_MOVZX)
            {
                const uint32_t sv = wf_sink_aext_eval_arg_cold(fc, &insn->src, insn->src_width, reg_val, mem_addr, mem_flags);
                res = w == 3u ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, sv) : sv;
            }
            else if (op == WF_AEXT_OP_MOVSX)
            {
                const uint32_t sv = wf_sink_aext_eval_arg_cold(fc, &insn->src, insn->src_width, reg_val, mem_addr, mem_flags);
                res = wf_sink_aext_sext_w_cold(fc, sv, insn->src_width, w);
            }
            else if (op == WF_AEXT_OP_ADD || op == WF_AEXT_OP_SUB || op == WF_AEXT_OP_AND || op == WF_AEXT_OP_OR || op == WF_AEXT_OP_XOR)
            {
                const uint32_t lhs = dst_mem ? wf_sink_aext_load_mem_w_cold(fc, mem_addr[dst], w, mem_flags[dst]) : wf_sink_aext_read_w_cold(fc, reg_val[dst], w);
                const uint32_t rhs = wf_sink_aext_eval_arg_cold(fc, &insn->src, w, reg_val, mem_addr, mem_flags);
                const bool self_zero = !dst_mem && insn->src.kind == WF_AEXT_ARG_REG && insn->src.op_idx == dst &&
                                       (op == WF_AEXT_OP_XOR || op == WF_AEXT_OP_SUB);
                if (self_zero)
                {
                    res = wf_b1_emit_iconst(fc, ir_ty, 0u);
                    last_lhs = res;
                    last_rhs = res;
                }
                else
                {
                    const uint8_t ir_op = op == WF_AEXT_OP_ADD
                                              ? WF_IR_OP_ADD
                                              : (op == WF_AEXT_OP_SUB ? WF_IR_OP_SUB
                                                                      : (op == WF_AEXT_OP_AND ? WF_IR_OP_AND : (op == WF_AEXT_OP_OR ? WF_IR_OP_OR : WF_IR_OP_XOR)));
                    res = wf_b1_emit_op2(fc, ir_op, ir_ty, lhs, rhs);
                    last_lhs = lhs;
                    last_rhs = rhs;
                }
                last_res = res;
                last_op = op;
                last_w = w;
            }
            else if (op == WF_AEXT_OP_NEG || op == WF_AEXT_OP_NOT || op == WF_AEXT_OP_INC || op == WF_AEXT_OP_DEC)
            {
                const uint32_t lhs = dst_mem ? wf_sink_aext_load_mem_w_cold(fc, mem_addr[dst], w, mem_flags[dst]) : wf_sink_aext_read_w_cold(fc, reg_val[dst], w);
                if (op == WF_AEXT_OP_NEG)
                {
                    res = wf_b1_emit_op1(fc, WF_IR_OP_NEG, ir_ty, lhs);
                    last_lhs = lhs;
                    last_rhs = lhs;
                    last_res = res;
                    last_op = op;
                    last_w = w;
                }
                else if (op == WF_AEXT_OP_NOT)
                {
                    res = wf_b1_emit_op1(fc, WF_IR_OP_NOT, ir_ty, lhs);
                }
                else
                {
                    const uint32_t one = wf_b1_emit_iconst(fc, ir_ty, 1u);
                    res = wf_b1_emit_op2(fc, op == WF_AEXT_OP_INC ? WF_IR_OP_ADD : WF_IR_OP_SUB, ir_ty, lhs, one);
                }
            }
            else if (op == WF_AEXT_OP_SHL || op == WF_AEXT_OP_SHR || op == WF_AEXT_OP_SAR)
            {
                uint32_t lhs = dst_mem ? wf_sink_aext_load_mem_w_cold(fc, mem_addr[dst], w, mem_flags[dst]) : wf_sink_aext_read_w_cold(fc, reg_val[dst], w);
                uint32_t cnt = insn->src.kind == WF_AEXT_ARG_CL ? wf_sink_aext_read_w_cold(fc, reg_val[insn->src.op_idx], 0u)
                                                                : wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)(uint8_t)insn->src.imm);
                const uint64_t cmask = w == 3u ? 63u : 31u;
                if (w == 3u)
                {
                    cnt = wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, cnt);
                }
                cnt = wf_b1_emit_op2(fc, WF_IR_OP_AND, ir_ty, cnt, wf_b1_emit_iconst(fc, ir_ty, cmask));
                if (op == WF_AEXT_OP_SAR && w < 2u)
                {
                    lhs = wf_sink_aext_sext_w_cold(fc, lhs, w, 2u);
                }
                const uint8_t ir_op = op == WF_AEXT_OP_SHL ? WF_IR_OP_SHL : (op == WF_AEXT_OP_SHR ? WF_IR_OP_LSHR : WF_IR_OP_ASHR);
                res = wf_b1_emit_op2(fc, ir_op, ir_ty, lhs, cnt);
            }
            else if (op == WF_AEXT_OP_IMUL)
            {
                if (insn->src.kind == WF_AEXT_ARG_IMM)
                {
                    const uint32_t a = wf_sink_aext_eval_arg_cold(fc, &insn->src2, w, reg_val, mem_addr, mem_flags);
                    const uint32_t b = wf_sink_aext_eval_arg_cold(fc, &insn->src, w, reg_val, mem_addr, mem_flags);
                    res = wf_b1_emit_op2(fc, WF_IR_OP_MUL, ir_ty, a, b);
                }
                else
                {
                    const uint32_t a = wf_sink_aext_read_w_cold(fc, reg_val[dst], w);
                    const uint32_t b = wf_sink_aext_eval_arg_cold(fc, &insn->src, w, reg_val, mem_addr, mem_flags);
                    res = wf_b1_emit_op2(fc, WF_IR_OP_MUL, ir_ty, a, b);
                }
            }

            if (wf_b1_ok(fc))
            {
                if (dst_mem)
                {
                    wf_sink_aext_store_mem_w_cold(fc, mem_addr[dst], res, w, mem_flags[dst]);
                }
                else
                {
                    reg_val[dst] = wf_sink_aext_write_w_cold(fc, reg_val[dst], res, w);
                }
            }
        }

        // 5. Compute any `=@cc<cond>` flag outputs from the last instruction.
        for (uint32_t i = 0u; fits && i < n_outs && wf_b1_ok(fc); i += 1u)
        {
            if (plan.op[i].is_flag)
            {
                flag_val[i] = wf_sink_aext_flag_cold(fc, last_op, last_w, last_lhs, last_rhs, last_res, plan.op[i].flag_cc);
            }
        }

        // 6. Emit trailing barrier and keep volatile outputs and memory addresses live.
        if (fits && (is_volatile || (clob_flags & BUSTER_WF_AEXT_CLOB_MEM) != 0u) && wf_b1_ok(fc))
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_INLINE_ASM, WF_IR_TY_VOID, BUSTER_WF_IR_F_VOLATILE,
                                     BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            if (is_volatile)
            {
                for (uint32_t i = 0u; i < n_ops && wf_b1_ok(fc); i += 1u)
                {
                    if (i < n_outs && plan.op[i].kind == WF_AEXT_KIND_REG)
                    {
                        wf_sink_asm_keep_cold(fc, wf_b1_make_rval(reg_val[i], u64_ty, 0u), false);
                    }
                    else if (i < n_outs && plan.op[i].is_flag)
                    {
                        wf_sink_asm_keep_cold(fc, wf_b1_make_rval(flag_val[i], wf_ty_scalar(2u, true), 0u), false);
                    }
                    else if (plan.op[i].kind == WF_AEXT_KIND_MEM)
                    {
                        wf_b1_emit_x86_sys(fc, WF_X86_KEEP, mem_addr[i]);
                    }
                }
            }
        }

        // 7. Store outputs in order (including reloading any temporary stack-spilled SSA memory outputs).
        for (uint32_t i = 0u; fits && i < n_outs && wf_b1_ok(fc); i += 1u)
        {
            if (plan.op[i].kind == WF_AEXT_KIND_REG)
            {
                const uint32_t dst_ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(v[i].wf_ty));
                const WfB1Val made = wf_b1_make_rval(reg_val[i], u64_ty, 0u);
                (void)wf_b1_store_to_lval(fc, v[i], dst_ty == u64_ty ? made : wf_sink_asm_moved_cold(fc, made, dst_ty));
            }
            else if (plan.op[i].kind == WF_AEXT_KIND_MEM && mem_temp[i])
            {
                const uint32_t dst_ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(v[i].wf_ty));
                const uint8_t lty = wf_b1_ir_ty_from_wfty(eng, dst_ty);
                const uint32_t ld = wf_b1_emit_load(fc, lty, mem_flags[i], mem_addr[i], 0u, wf_ir_meta_pack(1u, 0u));
                (void)wf_b1_store_to_lval(fc, v[i], wf_b1_make_rval(ld, dst_ty, 0u));
            }
            else if (plan.op[i].is_flag)
            {
                (void)wf_b1_store_to_lval(fc, v[i], wf_b1_make_rval(flag_val[i], wf_ty_scalar(2u, true), 0u));
            }
        }
    }
    return fits;
}
