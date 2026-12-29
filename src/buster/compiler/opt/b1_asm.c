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

// Extracts width W (2=i32, 3=i64) from 64-bit SSA value VAL64.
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

// Resolves the address of memory operand V[IDX] in B1, spilling a non-stack-homed SSA variable to a temporary slot (shared by vid).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_aext_mem_addr_cold(WfB1FnCtx* fc, WfB1Val v, bool init_store, uint32_t* ssa_vids, uint32_t* ssa_slots, uint32_t* ssa_count,
                                           bool* out_is_temp)
{
    uint32_t addr = wf_sink_asm_address_cold(fc, v);
    *out_is_temp = false;
    if (addr == BUSTER_WF_IR_VAL_NONE && wf_b1_v_kind(v) == WF_B1_V_VAR && !wf_ty_is_bitfield(v.wf_ty))
    {
        const uint32_t vid = wf_b1_v_id(v);
        uint32_t slot = BUSTER_WF_IR_VAL_NONE;
        bool found = false;
        for (uint32_t k = 0u; !found && k < *ssa_count; k += 1u)
        {
            if (ssa_vids[k] == vid)
            {
                slot = ssa_slots[k];
                found = true;
            }
        }
        if (!found)
        {
            const uint32_t ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(v.wf_ty));
            const uint32_t sz = wf_type_byte_size(fc->eng, ty);
            slot = wf_opt_ssa_emit_stack(fc->ssa, sz < 8u ? 8u : sz, 8u);
            ssa_vids[*ssa_count] = vid;
            ssa_slots[*ssa_count] = slot;
            *ssa_count += 1u;
            if (init_store && wf_b1_ok(fc))
            {
                const WfB1Val dst = wf_b1_v_make_addr(WF_B1_V_ADDR, slot, 0, ty, 0u, 0u);
                (void)wf_b1_store_to_lval(fc, dst, v);
            }
        }
        addr = slot;
        *out_is_temp = true;
    }
    return addr;
}

// Lowers a validated extended asm statement in B1 (#6802 LEA).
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
        bool mem_temp[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t ssa_vids[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t ssa_slots[BUSTER_WF_AEXT_MAX_OPS];
        uint32_t ssa_count = 0u;
        for (uint32_t i = 0u; i < BUSTER_WF_AEXT_MAX_OPS; i += 1u)
        {
            v[i] = wf_b1_v_none();
            reg_val[i] = BUSTER_WF_IR_VAL_NONE;
            mem_addr[i] = BUSTER_WF_IR_VAL_NONE;
            mem_temp[i] = false;
            ssa_vids[i] = 0u;
            ssa_slots[i] = BUSTER_WF_IR_VAL_NONE;
        }

        // 1. Evaluate outputs' lvalues in order; materialize +r inputs.
        for (uint32_t i = 0u; fits && i < n_outs && wf_b1_ok(fc); i += 1u)
        {
            v[i] = wf_sink_asm_expr_cold(sink, &ops[i]);
            const uint8_t vk = wf_b1_v_kind(v[i]);
            fits = vk == WF_B1_V_VAR || vk == WF_B1_V_ADDR || vk == WF_B1_V_SYM;
            if (fits && plan.op[i].kind == WF_AEXT_KIND_REG)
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
                mem_addr[j] = wf_sink_aext_mem_addr_cold(fc, v[j], true, ssa_vids, ssa_slots, &ssa_count, &mem_temp[j]);
                fits = mem_addr[j] != BUSTER_WF_IR_VAL_NONE;
            }
            else if (wf_b1_ok(fc) && plan.op[j].kind == WF_AEXT_KIND_REG)
            {
                const uint32_t target = plan.op[j].tied ? plan.op[j].tie : j;
                reg_val[target] = wf_b1_materialize_rval(fc, wf_sink_asm_moved_cold(fc, v[j], u64_ty));
                // If an untied input shares a fixed register with a non-early output (e.g. `=a` / `a`), seed the output's prior bits too.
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

        // 3. Lower instructions in order.
        for (uint32_t k = 0u; fits && k < plan.n_insns && wf_b1_ok(fc); k += 1u)
        {
            const WfAsmExtInsn* const insn = &plan.insn[k];
            if (insn->op == WF_AEXT_OP_LEA)
            {
                uint32_t addr64 = BUSTER_WF_IR_VAL_NONE;
                if (insn->src.kind == WF_AEXT_ARG_MEM)
                {
                    addr64 = wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, mem_addr[insn->src.op_idx]);
                }
                else
                {
                    const uint8_t aw = insn->src.addr_width;
                    const uint8_t ir_ty = aw == 2u ? WF_IR_TY_I32 : WF_IR_TY_I64;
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
                            iv = wf_b1_emit_op2(fc, WF_IR_OP_SHL, ir_ty, iv, wf_b1_emit_iconst(fc, ir_ty, insn->src.scale_log2));
                        }
                        sum = sum != BUSTER_WF_IR_VAL_NONE ? wf_b1_emit_op2(fc, WF_IR_OP_ADD, ir_ty, sum, iv) : iv;
                    }
                    if (insn->src.has_disp || sum == BUSTER_WF_IR_VAL_NONE)
                    {
                        const uint64_t udisp = aw == 2u ? (uint64_t)(uint32_t)(int32_t)insn->src.imm : (uint64_t)insn->src.imm;
                        const uint32_t dv = wf_b1_emit_iconst(fc, ir_ty, udisp);
                        sum = sum != BUSTER_WF_IR_VAL_NONE ? wf_b1_emit_op2(fc, WF_IR_OP_ADD, ir_ty, sum, dv) : dv;
                    }
                    addr64 = aw == 2u ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, sum) : sum;
                }
                const uint8_t dst = insn->dst.op_idx;
                const uint32_t dst_v = insn->width < 3u ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I32, addr64) : addr64;
                reg_val[dst] = wf_sink_aext_write_w_cold(fc, reg_val[dst], dst_v, insn->width);
            }
        }

        // 4. Emit memory/volatile barrier if requested.
        if (fits && (is_volatile || (clob_flags & BUSTER_WF_AEXT_CLOB_MEM) != 0u) && wf_b1_ok(fc))
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_INLINE_ASM, WF_IR_TY_VOID, BUSTER_WF_IR_F_VOLATILE,
                                     BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            if (is_volatile)
            {
                for (uint32_t i = 0u; i < n_outs && wf_b1_ok(fc); i += 1u)
                {
                    if (plan.op[i].kind == WF_AEXT_KIND_REG)
                    {
                        wf_sink_asm_keep_cold(fc, wf_b1_make_rval(reg_val[i], u64_ty, 0u), false);
                    }
                }
            }
        }

        // 5. Store outputs in order.
        for (uint32_t i = 0u; fits && i < n_outs && wf_b1_ok(fc); i += 1u)
        {
            if (plan.op[i].kind == WF_AEXT_KIND_REG)
            {
                const uint32_t dst_ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(v[i].wf_ty));
                const WfB1Val made = wf_b1_make_rval(reg_val[i], u64_ty, 0u);
                (void)wf_b1_store_to_lval(fc, v[i], dst_ty == u64_ty ? made : wf_sink_asm_moved_cold(fc, made, dst_ty));
            }
        }
    }
    return fits;
}
