// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path linear-time IR verifier (#5520, #5524 Opt-3.1):
//   - Structural block/phi/terminator/param integrity.
//   - Exact CFG edge-ordinal bijection (#4409) and phi arity.
//   - Iterative Cooper-Harvey-Kennedy dominators + O(1) Euler tour strict dominance (#4337 irreducible CFGs).
//   - Complete opcode type/width/signedness, volatile, _Atomic memory-order, FP-contract & wrapping flag checks.
//   - Independent iterative Tarjan SCC acyclic (loop_count == 0) and leaf soundness checks (#5523).
// Zero recursion, single return per function, zero goto, zero extra glibc calls.
#pragma once

#include <buster/compiler/c_wavefront_opt_ir.c>

static void wf_verify_fail(WfOptVerifyResult* res, uint8_t err, uint32_t fi, uint32_t bb, uint32_t iid, const char* msg)
{
    if (res->ok)
    {
        res->ok = false;
        res->err = err;
        res->func_idx = fi;
        res->bb_idx = bb;
        res->inst_idx = iid;
        (void)snprintf(res->msg, sizeof(res->msg), "%s", msg);
    }
}

static bool wf_verify_is_pow2_or_zero(uint32_t v)
{
    return v == 0u || (v & (v - 1u)) == 0u;
}

static bool wf_verify_op_allows_int_wrap_flags(uint8_t op, uint8_t ty)
{
    return wf_ir_type_is_int(ty) &&
           (op == WF_IR_OP_ADD || op == WF_IR_OP_SUB || op == WF_IR_OP_MUL || op == WF_IR_OP_SHL || op == WF_IR_OP_NEG);
}

static bool wf_verify_op_allows_exact(uint8_t op)
{
    return op == WF_IR_OP_SDIV || op == WF_IR_OP_UDIV || op == WF_IR_OP_LSHR || op == WF_IR_OP_ASHR;
}

static bool wf_verify_op_allows_volatile(uint8_t op)
{
    return op == WF_IR_OP_LOAD || op == WF_IR_OP_STORE || op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE ||
           op == WF_IR_OP_MEMSET || op == WF_IR_OP_AGG_LOAD || op == WF_IR_OP_AGG_STORE ||
           op == WF_IR_OP_ATOMIC_LOAD || op == WF_IR_OP_ATOMIC_STORE || op == WF_IR_OP_ATOMIC_RMW ||
           op == WF_IR_OP_ATOMIC_CAS || op == WF_IR_OP_INLINE_ASM;
}

static bool wf_verify_op_allows_fp_flags(uint8_t op)
{
    return op == WF_IR_OP_FADD || op == WF_IR_OP_FSUB || op == WF_IR_OP_FMUL || op == WF_IR_OP_FDIV ||
           op == WF_IR_OP_FNEG || op == WF_IR_OP_FMA || op == WF_IR_OP_FCMP || op == WF_IR_OP_FPTRUNC ||
           op == WF_IR_OP_FPEXT || op == WF_IR_OP_SITOFP || op == WF_IR_OP_UITOFP || op == WF_IR_OP_FPTOSI ||
           op == WF_IR_OP_FPTOUI;
}

static bool wf_verify_op_is_atomic(uint8_t op)
{
    return op == WF_IR_OP_ATOMIC_LOAD || op == WF_IR_OP_ATOMIC_STORE || op == WF_IR_OP_ATOMIC_RMW ||
           op == WF_IR_OP_ATOMIC_CAS || op == WF_IR_OP_FENCE;
}

static void wf_verify_check_use_dom(WfOptVerifyResult* res, const WfOptFunc* fn, const WfOptDomTree* dt,
                                    const uint32_t* inst_bb, uint32_t fi, uint32_t use_bb, uint32_t use_iid, uint32_t val_id)
{
    if (res->ok)
    {
        if (val_id >= fn->inst_count)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, use_bb, use_iid, "operand instruction ID out of range");
        }
        else if (fn->insts[val_id].ty == WF_IR_TY_VOID)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, use_bb, use_iid, "operand references a void instruction");
        }
        else if (dt->tin[use_bb] != 0u)
        {
            const uint32_t def_bb = inst_bb[val_id];
            const bool dom_ok = (def_bb == use_bb) ? (val_id < use_iid) : wf_opt_dom_dominates(dt, def_bb, use_bb);
            if (!dom_ok)
            {
                wf_verify_fail(res, WF_VERIFY_ERR_DOMINANCE, fi, use_bb, use_iid, "SSA def does not strictly dominate use");
            }
        }
    }
}

static bool wf_verify_sym_has_signature(const WfOptSymbol* sym)
{
    bool known = false;
    if (sym->kind == WF_IR_SYM_FUNC_DEF)
    {
        known = true;
    }
    else if (sym->kind == WF_IR_SYM_FUNC_EXTERN && (sym->flags & BUSTER_WF_IR_SYM_SIGNATURE_KNOWN) != 0u)
    {
        known = true;
    }
    return known;
}

static uint32_t wf_verify_value_agg_size(const WfOptModule* mod, const WfOptFunc* fn, uint32_t vid)
{
    uint32_t result = UINT32_MAX;
    uint32_t cur = vid;
    uint32_t steps = 0u;
    bool done = false;
    while (!done && cur < fn->inst_count && steps < 64u && result == UINT32_MAX)
    {
        const WfOptInst* const inst = &fn->insts[cur];
        if (inst->ty != WF_IR_TY_AGG)
        {
            done = true;
        }
        else if (inst->op == WF_IR_OP_PARAM)
        {
            result = wf_ir_aux_hi(fn->aux[cur].imm_u64);
            done = true;
        }
        else if (inst->op == WF_IR_OP_AGG_LOAD)
        {
            result = wf_ir_aux_lo(fn->aux[cur].imm_u64);
            done = true;
        }
        else if (inst->op == WF_IR_OP_CALL || inst->op == WF_IR_OP_CALL_HELPER)
        {
            const uint32_t sid = fn->aux[cur].alias_id;
            if (sid < mod->sym_count && mod->syms[sid].kind == WF_IR_SYM_FUNC_DEF &&
                mod->syms[sid].func_idx < mod->func_count)
            {
                result = mod->funcs[mod->syms[sid].func_idx].ret_agg_size;
            }
            done = true;
        }
        else if (inst->op == WF_IR_OP_PHI2)
        {
            cur = inst->op0;
            steps += 1u;
        }
        else if (inst->op == WF_IR_OP_PHI)
        {
            const uint32_t off = wf_ir_aux_lo(fn->aux[cur].imm_u64);
            if (off < fn->phi_arg_count)
            {
                cur = fn->phi_args[off];
                steps += 1u;
            }
            else
            {
                done = true;
            }
        }
        else
        {
            done = true;
        }
    }
    return result;
}

static void wf_verify_check_direct_call(WfOptVerifyResult* res, const WfOptModule* mod, const WfOptFunc* fn,
                                         uint32_t fi, uint32_t bb, uint32_t iid,
                                         uint32_t sid, uint32_t off, uint32_t cnt, uint8_t ret_ty)
{
    if (res->ok && sid < mod->sym_count)
    {
        const WfOptSymbol* const callee = &mod->syms[sid];
        if (wf_verify_sym_has_signature(callee))
        {
            if (callee->param_off > mod->param_used || callee->param_count > mod->param_used - callee->param_off)
            {
                wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid, "call callee parameter metadata out of range");
            }
            else if ((callee->is_variadic != 0u) ? (cnt < callee->param_count) : (cnt != callee->param_count))
            {
                wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid,
                               "call argument count does not match callee signature");
            }
            else if (ret_ty != callee->ret_ty)
            {
                wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid,
                               "call result type does not match callee return type");
            }
            else
            {
                for (uint32_t k = 0u; k < callee->param_count && k < cnt && res->ok; k += 1u)
                {
                    const uint32_t av = fn->call_args[off + k];
                    const uint8_t expected = mod->param_tys[callee->param_off + k];
                    if (av >= fn->inst_count || fn->insts[av].ty != expected)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid,
                                       "call fixed argument type does not match callee signature");
                    }
                    else if (expected == WF_IR_TY_AGG)
                    {
                        const uint32_t actual_sz = wf_verify_value_agg_size(mod, fn, av);
                        const uint32_t expected_sz = mod->param_agg_sizes[callee->param_off + k];
                        if (actual_sz != UINT32_MAX && actual_sz != expected_sz)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid,
                                           "call aggregate argument size does not match callee signature");
                        }
                    }
                }
            }
        }
    }
}

static void wf_verify_check_inst_types_and_flags(WfOptVerifyResult* res, const WfOptModule* mod, const WfOptFunc* fn,
                                                 const WfOptDomTree* dt, const uint32_t* inst_bb, uint32_t fi,
                                                 uint32_t bb, uint32_t iid)
{
    const WfOptInst* const inst = &fn->insts[iid];
    const WfOptInstAux* const aux = &fn->aux[iid];
    const uint8_t op = inst->op;
    const uint8_t ty = inst->ty;
    const uint16_t fl = inst->flags;

    if (op == WF_IR_OP_INVALID || op >= WF_IR_OP_COUNT || op == WF_IR_OP_SSA_READ)
    {
        wf_verify_fail(res, WF_VERIFY_ERR_INVALID_OP, fi, bb, iid, "invalid or unfinalized opcode");
    }
    else if (ty >= WF_IR_TY_COUNT)
    {
        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "invalid instruction type");
    }

    // 1. Flag well-formedness checks
    if (res->ok)
    {
        if ((fl & (BUSTER_WF_IR_F_NSW | BUSTER_WF_IR_F_NUW)) != 0u && (fl & BUSTER_WF_IR_F_WRAP) != 0u)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "conflicting NSW/NUW and WRAP flags on same op");
        }
        else if ((fl & (BUSTER_WF_IR_F_NSW | BUSTER_WF_IR_F_NUW | BUSTER_WF_IR_F_WRAP | BUSTER_WF_IR_F_RANGE_PROVED)) != 0u &&
                 !wf_verify_op_allows_int_wrap_flags(op, ty))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "integer overflow/wrap flag on incompatible op/type");
        }
        else if ((fl & BUSTER_WF_IR_F_EXACT) != 0u && !wf_verify_op_allows_exact(op))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "exact flag on non-div/shift op");
        }
        else if ((fl & BUSTER_WF_IR_F_VOLATILE) != 0u && !wf_verify_op_allows_volatile(op))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "volatile flag on non-memory op");
        }
        else if (((fl & (BUSTER_WF_IR_F_FP_CONTRACT_MASK | BUSTER_WF_IR_F_FP_FAST | BUSTER_WF_IR_F_FP_FENV)) != 0u) &&
                 !wf_verify_op_allows_fp_flags(op))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "FP contract/fast/fenv flag on non-FP op");
        }
        else if ((fl & BUSTER_WF_IR_F_ATOMIC_WEAK) != 0u && op != WF_IR_OP_ATOMIC_CAS)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "atomic weak flag only valid on atomic.cas");
        }

        const uint8_t mo = wf_ir_get_mo(fl);
        if (wf_verify_op_is_atomic(op))
        {
            if (mo == WF_IR_MO_NONE || mo >= WF_IR_MO_COUNT)
            {
                wf_verify_fail(res, WF_VERIFY_ERR_ATOMIC_ORDER, fi, bb, iid, "atomic/fence op missing valid memory order");
            }
            else if (op == WF_IR_OP_ATOMIC_LOAD && (mo == WF_IR_MO_RELEASE || mo == WF_IR_MO_ACQ_REL))
            {
                wf_verify_fail(res, WF_VERIFY_ERR_ATOMIC_ORDER, fi, bb, iid, "atomic.load forbids release/acq_rel order");
            }
            else if (op == WF_IR_OP_ATOMIC_STORE && (mo == WF_IR_MO_CONSUME || mo == WF_IR_MO_ACQUIRE || mo == WF_IR_MO_ACQ_REL))
            {
                wf_verify_fail(res, WF_VERIFY_ERR_ATOMIC_ORDER, fi, bb, iid, "atomic.store forbids consume/acquire/acq_rel order");
            }
        }
        else if (mo != WF_IR_MO_NONE)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_ATOMIC_ORDER, fi, bb, iid, "memory order flag set on non-atomic op");
        }
    }

    // 2. Operand dominance and per-opcode type checking
    if (res->ok)
    {
        switch (op)
        {
            case WF_IR_OP_NOP:
            case WF_IR_OP_FENCE:
            case WF_IR_OP_UNREACHABLE:
            case WF_IR_OP_INLINE_ASM:
                if (ty != WF_IR_TY_VOID)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "void op has non-void result type");
                }
                break;
            case WF_IR_OP_PARAM:
                if (bb != 0u)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_PARAM_PLACEMENT, fi, bb, iid, "param instruction outside entry bb0");
                }
                else
                {
                    const uint32_t pidx = wf_ir_aux_lo(aux->imm_u64);
                    if (pidx >= fn->param_count)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_PARAM_PLACEMENT, fi, bb, iid, "param index out of range");
                    }
                    else if (ty != mod->param_tys[fn->param_off + pidx])
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "param type does not match signature");
                    }
                }
                break;
            case WF_IR_OP_ICONST:
                if (!wf_ir_type_is_int(ty) && !wf_ir_type_is_mask(ty) && ty != WF_IR_TY_PTR)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "iconst requires integer/mask/ptr type");
                }
                break;
            case WF_IR_OP_FCONST:
                if (!wf_ir_type_is_fp(ty))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "fconst requires f32/f64/f80 type");
                }
                else if (ty == WF_IR_TY_F80 && wf_ir_aux_lo(aux->imm_u64) >= fn->const_pool_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "f80 const pool index out of range");
                }
                break;
            case WF_IR_OP_SYMADDR:
                if (ty != WF_IR_TY_PTR)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "symaddr must produce ptr");
                }
                else if (wf_ir_aux_lo(aux->imm_u64) >= mod->sym_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_SYMBOL, fi, bb, iid, "symaddr references out-of-range symbol");
                }
                break;
            case WF_IR_OP_BLOCKADDR:
                if (ty != WF_IR_TY_PTR)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "blockaddr must produce ptr");
                }
                else if (wf_ir_aux_lo(aux->imm_u64) >= fn->block_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_CFG_EDGE, fi, bb, iid, "blockaddr target BB out of range");
                }
                break;
            case WF_IR_OP_ALLOCA:
                if (inst->op0 != BUSTER_WF_IR_VAL_NONE)
                {
                    wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                    if (res->ok && fn->insts[inst->op0].ty != WF_IR_TY_I64)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "dynamic alloca size must be i64");
                    }
                }
                if (res->ok)
                {
                    if (ty != WF_IR_TY_PTR)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "alloca must produce ptr");
                    }
                    else if (!wf_verify_is_pow2_or_zero(wf_ir_aux_hi(aux->imm_u64)))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "alloca align must be power of two");
                    }
                }
                break;
            case WF_IR_OP_UNDEF:
                if (ty == WF_IR_TY_VOID)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "undef cannot have void type");
                }
                break;
            case WF_IR_OP_PHI2:
            {
                if (ty == WF_IR_TY_VOID)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "phi2 cannot have void type");
                }
                else if (fn->blocks[bb].pred_count != 2u)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_PHI_ARITY, fi, bb, iid, "phi2 block does not have pred_count == 2");
                }
                else
                {
                    const uint32_t vals[2] = { inst->op0, inst->op1 };
                    for (uint32_t k = 0u; k < 2u && res->ok; k += 1u)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(verify_phi_args_checked, 1u);
                        const uint32_t v = vals[k];
                        const uint32_t p = fn->preds[fn->blocks[bb].pred_off + k];
                        if (v >= fn->inst_count)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "phi2 operand out of range");
                        }
                        else if (fn->insts[v].ty != ty)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "phi2 operand type mismatch");
                        }
                        else if (dt->tin[bb] != 0u && p < fn->block_count && dt->tin[p] != 0u)
                        {
                            const uint32_t dbb = inst_bb[v];
                            if (!wf_opt_dom_dominates(dt, dbb, p))
                            {
                                wf_verify_fail(res, WF_VERIFY_ERR_PHI_DOMINANCE, fi, bb, iid,
                                               "phi2 incoming def does not dominate predecessor (#4337)");
                            }
                        }
                    }
                }
                break;
            }
            case WF_IR_OP_PHI:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                if (ty == WF_IR_TY_VOID)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "phi cannot have void type");
                }
                else if (cnt == 0u || cnt != fn->blocks[bb].pred_count || off + cnt > fn->phi_arg_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_PHI_ARITY, fi, bb, iid, "phi incoming count != block pred_count");
                }
                else
                {
                    for (uint32_t k = 0u; k < cnt && res->ok; k += 1u)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(verify_phi_args_checked, 1u);
                        const uint32_t v = fn->phi_args[off + k];
                        const uint32_t p = fn->preds[fn->blocks[bb].pred_off + k];
                        if (v >= fn->inst_count)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "phi operand out of range");
                        }
                        else if (fn->insts[v].ty != ty)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "phi operand type mismatch");
                        }
                        else if (dt->tin[bb] != 0u && p < fn->block_count && dt->tin[p] != 0u)
                        {
                            const uint32_t dbb = inst_bb[v];
                            if (!wf_opt_dom_dominates(dt, dbb, p))
                            {
                                wf_verify_fail(res, WF_VERIFY_ERR_PHI_DOMINANCE, fi, bb, iid,
                                               "phi incoming def does not dominate predecessor (#4337)");
                            }
                        }
                    }
                }
                break;
            }
            case WF_IR_OP_ADD:
            case WF_IR_OP_SUB:
            case WF_IR_OP_MUL:
            case WF_IR_OP_SDIV:
            case WF_IR_OP_UDIV:
            case WF_IR_OP_SREM:
            case WF_IR_OP_UREM:
            case WF_IR_OP_AND:
            case WF_IR_OP_OR:
            case WF_IR_OP_XOR:
            case WF_IR_OP_SHL:
            case WF_IR_OP_LSHR:
            case WF_IR_OP_ASHR:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok && ((!wf_ir_type_is_int(ty) && !wf_ir_type_is_mask(ty)) ||
                                fn->insts[inst->op0].ty != ty || fn->insts[inst->op1].ty != ty))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "integer binop type mismatch");
                }
                break;
            case WF_IR_OP_NEG:
            case WF_IR_OP_NOT:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && ((!wf_ir_type_is_int(ty) && !wf_ir_type_is_mask(ty)) || fn->insts[inst->op0].ty != ty))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "integer unop type mismatch");
                }
                break;
            case WF_IR_OP_I128_MAKE:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok && (ty != WF_IR_TY_I128 || fn->insts[inst->op0].ty != WF_IR_TY_I64 ||
                                fn->insts[inst->op1].ty != WF_IR_TY_I64))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "i128.make requires (i64, i64) -> i128");
                }
                break;
            case WF_IR_OP_I128_LO:
            case WF_IR_OP_I128_HI:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (ty != WF_IR_TY_I64 || fn->insts[inst->op0].ty != WF_IR_TY_I128))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "i128.lo/hi requires i128 -> i64");
                }
                break;
            case WF_IR_OP_FADD:
            case WF_IR_OP_FSUB:
            case WF_IR_OP_FMUL:
            case WF_IR_OP_FDIV:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok && (!wf_ir_type_is_fp(ty) || fn->insts[inst->op0].ty != ty || fn->insts[inst->op1].ty != ty))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "FP binop type mismatch");
                }
                break;
            case WF_IR_OP_FNEG:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_fp(ty) || fn->insts[inst->op0].ty != ty))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "fneg type mismatch");
                }
                break;
            case WF_IR_OP_FMA:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op2);
                if (res->ok && (!wf_ir_type_is_fp(ty) || fn->insts[inst->op0].ty != ty ||
                                fn->insts[inst->op1].ty != ty || fn->insts[inst->op2].ty != ty))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "fma operand/result type mismatch");
                }
                break;
            case WF_IR_OP_ICMP:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok)
                {
                    const uint8_t t0 = fn->insts[inst->op0].ty;
                    if (ty != WF_IR_TY_I1 || wf_ir_aux_lo(aux->imm_u64) >= WF_IR_ICMP_COUNT ||
                        fn->insts[inst->op1].ty != t0 || (!wf_ir_type_is_int(t0) && t0 != WF_IR_TY_PTR))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "icmp type or predicate mismatch");
                    }
                }
                break;
            case WF_IR_OP_FCMP:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok)
                {
                    const uint8_t t0 = fn->insts[inst->op0].ty;
                    if (ty != WF_IR_TY_I1 || wf_ir_aux_lo(aux->imm_u64) >= WF_IR_FCMP_COUNT ||
                        fn->insts[inst->op1].ty != t0 || !wf_ir_type_is_fp(t0))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "fcmp type or predicate mismatch");
                    }
                }
                break;
            case WF_IR_OP_SELECT:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op2);
                if (res->ok && (ty == WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_I1 ||
                                fn->insts[inst->op1].ty != ty || fn->insts[inst->op2].ty != ty))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "select operand/result type mismatch");
                }
                break;
            case WF_IR_OP_TRUNC:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_int(ty) || !wf_ir_type_is_int(fn->insts[inst->op0].ty) ||
                                wf_ir_type_bits(ty) >= wf_ir_type_bits(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "trunc requires narrower integer result");
                }
                break;
            case WF_IR_OP_ZEXT:
            case WF_IR_OP_SEXT:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_int(ty) || !wf_ir_type_is_int(fn->insts[inst->op0].ty) ||
                                wf_ir_type_bits(ty) <= wf_ir_type_bits(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "zext/sext requires wider integer result");
                }
                break;
            case WF_IR_OP_FPTRUNC:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_fp(ty) || !wf_ir_type_is_fp(fn->insts[inst->op0].ty) ||
                                wf_ir_type_bits(ty) >= wf_ir_type_bits(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "fptrunc requires narrower FP result");
                }
                break;
            case WF_IR_OP_FPEXT:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_fp(ty) || !wf_ir_type_is_fp(fn->insts[inst->op0].ty) ||
                                wf_ir_type_bits(ty) <= wf_ir_type_bits(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "fpext requires wider FP result");
                }
                break;
            case WF_IR_OP_SITOFP:
            case WF_IR_OP_UITOFP:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_fp(ty) || !wf_ir_type_is_int(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "sitofp/uitofp requires int -> fp");
                }
                break;
            case WF_IR_OP_FPTOSI:
            case WF_IR_OP_FPTOUI:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_int(ty) || !wf_ir_type_is_fp(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "fptosi/fptoui requires fp -> int");
                }
                break;
            case WF_IR_OP_PTRTOINT:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_int(ty) || fn->insts[inst->op0].ty != WF_IR_TY_PTR))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "ptrtoint requires ptr -> int");
                }
                break;
            case WF_IR_OP_INTTOPTR:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (ty != WF_IR_TY_PTR || !wf_ir_type_is_int(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "inttoptr requires int -> ptr");
                }
                break;
            case WF_IR_OP_BITCAST:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (wf_ir_type_bits(ty) == 0u || wf_ir_type_bits(ty) != wf_ir_type_bits(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "bitcast requires equal bit widths");
                }
                break;
            case WF_IR_OP_PTRADD:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok && (ty != WF_IR_TY_PTR || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                                (fn->insts[inst->op1].ty != WF_IR_TY_I64 && fn->insts[inst->op1].ty != WF_IR_TY_I32)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "ptradd requires (ptr, i32/i64) -> ptr");
                }
                break;
            case WF_IR_OP_LOAD:
            case WF_IR_OP_ATOMIC_LOAD:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok)
                {
                    if (ty == WF_IR_TY_VOID || ty == WF_IR_TY_AGG || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                        !wf_verify_is_pow2_or_zero(wf_ir_meta_lo(aux->meta)))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "load requires ptr and scalar/vec type");
                    }
                    else if (op == WF_IR_OP_ATOMIC_LOAD &&
                             !(ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16 || ty == WF_IR_TY_I32 ||
                               ty == WF_IR_TY_I64 || ty == WF_IR_TY_PTR))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "atomic.load requires i8/i16/i32/i64/ptr");
                    }
                }
                break;
            case WF_IR_OP_STORE:
            case WF_IR_OP_ATOMIC_STORE:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok)
                {
                    const uint8_t vty = fn->insts[inst->op1].ty;
                    if (ty != WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                        vty == WF_IR_TY_VOID || vty == WF_IR_TY_AGG ||
                        !wf_verify_is_pow2_or_zero(wf_ir_meta_lo(aux->meta)))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "store requires (ptr, scalar/vec) -> void");
                    }
                    else if (op == WF_IR_OP_ATOMIC_STORE &&
                             !(vty == WF_IR_TY_I8 || vty == WF_IR_TY_I16 || vty == WF_IR_TY_I32 ||
                               vty == WF_IR_TY_I64 || vty == WF_IR_TY_PTR))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "atomic.store requires i8/i16/i32/i64/ptr");
                    }
                }
                break;
            case WF_IR_OP_MEMCPY:
            case WF_IR_OP_MEMMOVE:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op2);
                if (res->ok && (ty != WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                                fn->insts[inst->op1].ty != WF_IR_TY_PTR || !wf_ir_type_is_int(fn->insts[inst->op2].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "memcpy/memmove requires (ptr, ptr, int)");
                }
                break;
            case WF_IR_OP_MEMSET:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op2);
                if (res->ok && (ty != WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                                !wf_ir_type_is_int(fn->insts[inst->op1].ty) || !wf_ir_type_is_int(fn->insts[inst->op2].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "memset requires (ptr, int, int)");
                }
                break;
            case WF_IR_OP_AGG_LOAD:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (ty != WF_IR_TY_AGG || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                                wf_ir_aux_lo(aux->imm_u64) == 0u))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "agg.load requires ptr, size > 0 -> agg");
                }
                break;
            case WF_IR_OP_AGG_STORE:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok && (ty != WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                                fn->insts[inst->op1].ty != WF_IR_TY_AGG || wf_ir_aux_lo(aux->imm_u64) == 0u))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "agg.store requires (ptr, agg, size > 0)");
                }
                break;
            case WF_IR_OP_ATOMIC_RMW:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok && (wf_ir_aux_lo(aux->imm_u64) >= WF_IR_RMW_COUNT ||
                                fn->insts[inst->op0].ty != WF_IR_TY_PTR || fn->insts[inst->op1].ty != ty ||
                                !(ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16 || ty == WF_IR_TY_I32 ||
                                  ty == WF_IR_TY_I64 || (ty == WF_IR_TY_PTR && wf_ir_aux_lo(aux->imm_u64) == WF_IR_RMW_XCHG))))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "atomic.rmw operand/type mismatch");
                }
                break;
            case WF_IR_OP_ATOMIC_CAS:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op2);
                if (res->ok && (fn->insts[inst->op0].ty != WF_IR_TY_PTR || fn->insts[inst->op1].ty != ty ||
                                fn->insts[inst->op2].ty != ty ||
                                !(ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16 || ty == WF_IR_TY_I32 ||
                                  ty == WF_IR_TY_I64 || ty == WF_IR_TY_PTR)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "atomic.cas requires (ptr, T, T) -> T");
                }
                break;
            case WF_IR_OP_LOAD_ALIGNED_PAGE:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op2);
                if (res->ok)
                {
                    const uint32_t blk_b = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t elem_b = wf_ir_aux_hi(aux->imm_u64);
                    const uint8_t mty = fn->insts[inst->op1].ty;
                    if (!wf_ir_type_is_vec(ty) || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                        (!wf_ir_type_is_mask(mty) && mty != WF_IR_TY_I64) || fn->insts[inst->op2].ty != ty ||
                        blk_b != wf_ir_type_bytes(ty) ||
                        !(elem_b == 1u || elem_b == 2u || elem_b == 4u || elem_b == 8u))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid,
                                       "load.aligned_page requires (ptr, mask, vec) matching block/elem sizes");
                    }
                }
                break;
            case WF_IR_OP_VBROADCAST:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (!wf_ir_type_is_vec(ty) || wf_ir_type_bytes(fn->insts[inst->op0].ty) == 0u))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "vbroadcast requires scalar -> vec");
                }
                break;
            case WF_IR_OP_VEXTRACT_LANE:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok)
                {
                    const uint32_t lane = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t elem = wf_ir_aux_hi(aux->imm_u64);
                    const uint8_t vty = fn->insts[inst->op0].ty;
                    if (!wf_ir_type_is_vec(vty) || elem == 0u || wf_ir_type_bytes(ty) != elem ||
                        (lane + 1u) * elem > wf_ir_type_bytes(vty))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "vextract lane/elem out of bounds");
                    }
                }
                break;
            case WF_IR_OP_VINSERT_LANE:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok)
                {
                    const uint32_t lane = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t elem = wf_ir_aux_hi(aux->imm_u64);
                    if (!wf_ir_type_is_vec(ty) || fn->insts[inst->op0].ty != ty || elem == 0u ||
                        wf_ir_type_bytes(fn->insts[inst->op1].ty) != elem || (lane + 1u) * elem > wf_ir_type_bytes(ty))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "vinsert lane/elem mismatch");
                    }
                }
                break;
            case WF_IR_OP_CALL:
            case WF_IR_OP_CALL_HELPER:
            {
                const uint32_t sid = aux->alias_id;
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                if (sid >= mod->sym_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_SYMBOL, fi, bb, iid, "call callee symbol out of range");
                }
                else if (off + cnt > fn->call_arg_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "call arg range out of bounds");
                }
                else
                {
                    for (uint32_t k = 0u; k < cnt && res->ok; k += 1u)
                    {
                        wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, fn->call_args[off + k]);
                    }
                    wf_verify_check_direct_call(res, mod, fn, fi, bb, iid, sid, off, cnt, ty);
                }
                break;
            }
            case WF_IR_OP_CALL_IND:
            {
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                if (res->ok && fn->insts[inst->op0].ty != WF_IR_TY_PTR)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "call.ind target must be ptr");
                }
                else if (res->ok && off + cnt > fn->call_arg_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "call.ind arg range out of bounds");
                }
                else
                {
                    for (uint32_t k = 0u; k < cnt && res->ok; k += 1u)
                    {
                        wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, fn->call_args[off + k]);
                    }
                }
                break;
            }
            case WF_IR_OP_VA_START:
            case WF_IR_OP_VA_END:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (ty != WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_PTR))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "va_start/va_end requires ptr -> void");
                }
                break;
            case WF_IR_OP_VA_COPY:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op1);
                if (res->ok && (ty != WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_PTR ||
                                fn->insts[inst->op1].ty != WF_IR_TY_PTR))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "va_copy requires (ptr, ptr) -> void");
                }
                break;
            case WF_IR_OP_VA_ARG:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (ty == WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_PTR))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "va_arg requires ptr -> non-void");
                }
                break;
            case WF_IR_OP_BR:
                if (ty != WF_IR_TY_VOID)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "br must be void");
                }
                break;
            case WF_IR_OP_COND_BR:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (ty != WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_I1))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "cond_br requires i1 condition");
                }
                break;
            case WF_IR_OP_BR_TABLE:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok && (ty != WF_IR_TY_VOID || !wf_ir_type_is_int(fn->insts[inst->op0].ty)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "br_table requires integer index");
                }
                break;
            case WF_IR_OP_INDIRECT_BR:
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                if (res->ok)
                {
                    const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                    if (ty != WF_IR_TY_VOID || fn->insts[inst->op0].ty != WF_IR_TY_PTR || cnt == 0u ||
                        off + cnt > fn->ind_target_count)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_CFG_EDGE, fi, bb, iid, "indirect_br invalid ptr or empty targets");
                    }
                    else
                    {
                        for (uint32_t k = 0u; k < cnt; k += 1u)
                        {
                            const uint32_t tbb = fn->ind_targets[off + k].target_bb;
                            if (tbb >= fn->block_count || (fn->blocks[tbb].flags & BUSTER_WF_BB_ADDR_TAKEN) == 0u)
                            {
                                wf_verify_fail(res, WF_VERIFY_ERR_CFG_EDGE, fi, bb, iid,
                                               "indirect_br target block missing [addr_taken] flag");
                                break;
                            }
                        }
                    }
                }
                break;
            case WF_IR_OP_RET:
                if (fn->ret_ty == WF_IR_TY_VOID)
                {
                    if (inst->op0 != BUSTER_WF_IR_VAL_NONE)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "void function ret has operand");
                    }
                }
                else
                {
                    wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                    if (res->ok && fn->insts[inst->op0].ty != fn->ret_ty)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "ret operand type != function ret_ty");
                    }
                }
                break;
            default:
                break;
        }
    }
}

// Linear-time verifier for one function (O(I + V + E), zero recursion).
static WfOptVerifyResult wf_opt_verify_func(WfOptIrArena* scratch, const WfOptModule* mod, uint32_t fi)
{
    WfOptVerifyResult res;
    memset(&res, 0, sizeof(res));
    res.ok = true;
    res.func_idx = fi;

    const WfOptFunc* const fn = &mod->funcs[fi];
    const uint32_t nb = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const size_t saved_used = scratch->used;

    if (nb == 0u)
    {
        wf_verify_fail(&res, WF_VERIFY_ERR_EMPTY_FUNC, fi, 0u, 0u, "function has zero basic blocks");
    }
    else if (fn->blocks[0].pred_count != 0u)
    {
        wf_verify_fail(&res, WF_VERIFY_ERR_ENTRY_HAS_PREDS, fi, 0u, 0u, "entry block bb0 must have pred_count == 0");
    }

    uint32_t* inst_bb = NULL;
    uint8_t* pred_slot_hit = NULL;
    uint8_t* param_seen = NULL;
    if (res.ok)
    {
        inst_bb = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)(ni == 0u ? 1u : ni) * sizeof(uint32_t), 64u);
        pred_slot_hit = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)(fn->pred_count == 0u ? 1u : fn->pred_count), 64u);
        param_seen = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)(fn->param_count == 0u ? 1u : fn->param_count), 64u);
        if (inst_bb == NULL || pred_slot_hit == NULL || param_seen == NULL)
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_OOM, fi, 0u, 0u, "verifier scratch arena exhausted");
        }
    }

    // 1. Block contiguity, phi placement, terminator placement, param uniqueness & inst_bb map
    uint32_t expected_off = 0u;
    for (uint32_t b = 0u; b < nb && res.ok; b += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        if (blk->inst_count == 0u || blk->inst_off != expected_off || blk->inst_off + blk->inst_count > ni ||
            blk->phi_count > blk->inst_count)
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_BLOCK_RANGE, fi, b, blk->inst_off, "invalid/non-contiguous block range");
            break;
        }
        expected_off += blk->inst_count;

        // AVX-512 bulk fill of inst_bb[] for large blocks (data-parallel scan prep).
        uint32_t k = 0u;
        const __m512i vbb = _mm512_set1_epi32((int)b);
        while (k + 16u <= blk->inst_count)
        {
            _mm512_storeu_si512((void*)(inst_bb + blk->inst_off + k), vbb);
            k += 16u;
        }
        while (k < blk->inst_count)
        {
            inst_bb[blk->inst_off + k] = b;
            k += 1u;
        }

        for (uint32_t i = 0u; i < blk->inst_count && res.ok; i += 1u)
        {
            const uint32_t iid = blk->inst_off + i;
            const uint8_t op = fn->insts[iid].op;
            const bool is_last = (i + 1u == blk->inst_count);
            if (i < blk->phi_count)
            {
                if (!wf_ir_op_is_phi(op))
                {
                    wf_verify_fail(&res, WF_VERIFY_ERR_PHI_PLACEMENT, fi, b, iid, "non-phi within leading phi_count");
                }
            }
            else if (wf_ir_op_is_phi(op))
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_PHI_PLACEMENT, fi, b, iid, "phi instruction placed after non-phi");
            }
            if (is_last && !wf_ir_op_is_terminator(op))
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_TERMINATOR, fi, b, iid, "basic block does not end with a terminator");
            }
            else if (!is_last && wf_ir_op_is_terminator(op))
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_TERMINATOR, fi, b, iid, "terminator placed before end of basic block");
            }
            if (op == WF_IR_OP_PARAM)
            {
                const uint32_t pidx = wf_ir_aux_lo(fn->aux[iid].imm_u64);
                if (b != 0u || pidx >= fn->param_count || param_seen[pidx] != 0u)
                {
                    wf_verify_fail(&res, WF_VERIFY_ERR_PARAM_PLACEMENT, fi, b, iid, "duplicate or misplaced param");
                }
                else
                {
                    param_seen[pidx] = 1u;
                }
            }
        }
    }
    if (res.ok && expected_off != ni)
    {
        wf_verify_fail(&res, WF_VERIFY_ERR_BLOCK_RANGE, fi, nb - 1u, expected_off, "orphan instructions outside blocks");
    }

    // 2. Exact CFG & edge-ordinal bijection (#4409)
    for (uint32_t b = 0u; b < nb && res.ok; b += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t ns = wf_opt_term_succ_count(fn, b);
        if (ns != blk->succ_count || blk->succ_off + ns > fn->succ_count || blk->pred_off + blk->pred_count > fn->pred_count)
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_CFG_EDGE, fi, b, blk->inst_off + blk->inst_count - 1u,
                           "block succ/pred metadata disagrees with terminator");
            break;
        }
        for (uint32_t s = 0u; s < ns && res.ok; s += 1u)
        {
            BUSTER_WF_OPT_METRIC_ADD(verify_edges_checked, 1u);
            uint32_t ord = UINT32_MAX;
            const uint32_t dst = wf_opt_term_succ_at(fn, b, s, &ord);
            if (dst >= nb || fn->succs[blk->succ_off + s] != dst)
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_CFG_EDGE, fi, b, blk->inst_off + blk->inst_count - 1u,
                               "terminator successor out of bounds or succs[] mismatch");
            }
            else
            {
                const WfOptBlock* const dblk = &fn->blocks[dst];
                if (ord >= dblk->pred_count || fn->preds[dblk->pred_off + ord] != b)
                {
                    wf_verify_fail(&res, WF_VERIFY_ERR_EDGE_ORDINAL, fi, b, blk->inst_off + blk->inst_count - 1u,
                                   "edge ordinal invalid or preds[dst][ord] != src (#4409)");
                }
                else if (pred_slot_hit[dblk->pred_off + ord] != 0u)
                {
                    wf_verify_fail(&res, WF_VERIFY_ERR_EDGE_ORDINAL, fi, b, blk->inst_off + blk->inst_count - 1u,
                                   "duplicate CFG edge ordinal targeting same pred slot (#4409)");
                }
                else
                {
                    pred_slot_hit[dblk->pred_off + ord] = 1u;
                }
            }
        }
    }
    for (uint32_t p = 0u; p < fn->pred_count && res.ok; p += 1u)
    {
        if (pred_slot_hit[p] == 0u)
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_EDGE_ORDINAL, fi, 0u, 0u, "unmatched predecessor slot in preds[]");
        }
    }

    // 3. Iterative Cooper-Harvey-Kennedy dominators + O(1) Euler tour dominance + operand/type/flag verification
    WfOptDomTree dt;
    if (res.ok)
    {
        if (!wf_opt_compute_doms(scratch, fn, &dt))
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_OOM, fi, 0u, 0u, "failed to compute dominator tree");
        }
        else
        {
            BUSTER_WF_OPT_METRIC_MAX(verify_scratch_peak_bytes, scratch->used);
            for (uint32_t b = 0u; b < nb && res.ok; b += 1u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t i = 0u; i < blk->inst_count && res.ok; i += 1u)
                {
                    BUSTER_WF_OPT_METRIC_ADD(verify_insts_checked, 1u);
                    wf_verify_check_inst_types_and_flags(&res, mod, fn, &dt, inst_bb, fi, b, blk->inst_off + i);
                }
            }
        }
    }

    // 4. Independent iterative Tarjan SCC acyclic & leaf soundness verification (#5523, #5524)
    if (res.ok)
    {
        WfOptCfgAnalysis actual;
        if (!wf_opt_analyze_cfg_into(scratch, fn, &actual, NULL, NULL))
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_OOM, fi, 0u, 0u, "failed independent Tarjan SCC analysis");
        }
        else
        {
            const bool claimed_acyclic = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
            const bool claimed_leaf = (fn->flags & BUSTER_WF_IR_FN_LEAF) != 0u;
            if (claimed_acyclic && actual.cycle_scc_count != 0u)
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_FAKE_ACYCLIC, fi, 0u, 0u,
                               "function claims ACYCLIC despite Tarjan SCC cycle / backward goto / irreducible loop");
            }
            else if (fn->loop_count != actual.cycle_scc_count)
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_LOOP_COUNT, fi, 0u, 0u,
                               "function loop_count disagrees with independent Tarjan SCC cycle count");
            }
            else if (claimed_leaf && actual.call_site_count != 0u)
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_FAKE_LEAF, fi, 0u, 0u,
                               "function claims LEAF despite direct/indirect/helper call or inline asm");
            }
        }
    }

    scratch->used = saved_used;
    return res;
}

static WfOptVerifyResult wf_opt_verify_module(WfOptIrArena* scratch, const WfOptModule* mod)
{
    WfOptVerifyResult res;
    memset(&res, 0, sizeof(res));
    res.ok = true;
    for (uint32_t fi = 0u; fi < mod->func_count && res.ok; fi += 1u)
    {
        res = wf_opt_verify_func(scratch, mod, fi);
    }
    return res;
}
