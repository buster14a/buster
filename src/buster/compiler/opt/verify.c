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

#include <buster/compiler/opt/ir.c>
#include <buster/compiler/opt/x86_64/mop_vec.h>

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

static void wf_verify_piece(WfOptVerifyResult* res, const WfOptInstAux* aux, uint32_t fi, uint32_t bb, uint32_t iid)
{
    const uint32_t piece = wf_ir_aux_hi(aux->imm_u64);
    if (res->ok && piece != 0u && piece != BUSTER_WF_IR_PIECE)
    {
        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "a copy's piece is 16 bytes, or none is given");
    }
}

static bool wf_verify_op_has_trait(uint8_t op, uint32_t trait)
{
    bool has = false;
    if (op < WF_IR_OP_COUNT && (wf_ir_op_traits[op] & trait) != 0u)
    {
        has = true;
    }
    return has;
}

static bool wf_verify_op_allows_int_wrap_flags(uint8_t op, uint8_t ty)
{
    bool allowed = false;
    if (wf_ir_type_is_int(ty) && wf_verify_op_has_trait(op, WF_IR_TR_INT_WRAP))
    {
        allowed = true;
    }
    return allowed;
}

static bool wf_verify_op_allows_exact(uint8_t op)
{
    return wf_verify_op_has_trait(op, WF_IR_TR_EXACT);
}

static bool wf_verify_op_allows_volatile(uint8_t op)
{
    return wf_verify_op_has_trait(op, WF_IR_TR_VOLATILE);
}

static bool wf_verify_op_allows_fp_flags(uint8_t op)
{
    return wf_verify_op_has_trait(op, WF_IR_TR_FP_FLAGS);
}

static bool wf_verify_op_is_atomic(uint8_t op)
{
    return wf_verify_op_has_trait(op, WF_IR_TR_ATOMIC);
}

static bool wf_verify_op_allows_atomic_weak(uint8_t op)
{
    return wf_verify_op_has_trait(op, WF_IR_TR_ATOMIC_WEAK);
}

static bool wf_verify_result_type_ok(uint8_t rule, uint8_t ty)
{
    bool ok = true;
    switch (rule)
    {
        case WF_IR_RT_NONE: ok = true; break;
        case WF_IR_RT_VOID: ok = (ty == WF_IR_TY_VOID); break;
        case WF_IR_RT_NONVOID: ok = (ty != WF_IR_TY_VOID); break;
        case WF_IR_RT_INT: ok = wf_ir_type_is_int(ty); break;
        case WF_IR_RT_MASK: ok = wf_ir_type_is_mask(ty); break;
        case WF_IR_RT_ICONST:
            ok = wf_ir_type_is_int(ty) || wf_ir_type_is_mask(ty) || ty == WF_IR_TY_PTR;
            break;
        case WF_IR_RT_FP: ok = wf_ir_type_is_fp(ty); break;
        case WF_IR_RT_PTR: ok = (ty == WF_IR_TY_PTR); break;
        case WF_IR_RT_I1: ok = (ty == WF_IR_TY_I1); break;
        case WF_IR_RT_I64: ok = (ty == WF_IR_TY_I64); break;
        case WF_IR_RT_I128: ok = (ty == WF_IR_TY_I128); break;
        case WF_IR_RT_AGG: ok = (ty == WF_IR_TY_AGG); break;
        case WF_IR_RT_VEC: ok = wf_ir_type_is_vec(ty); break;
        case WF_IR_RT_LOAD: ok = (ty != WF_IR_TY_VOID && ty != WF_IR_TY_AGG); break;
        case WF_IR_RT_ATOMIC:
            ok = (ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16 || ty == WF_IR_TY_I32 || ty == WF_IR_TY_I64 ||
                  ty == WF_IR_TY_PTR);
            break;
        case WF_IR_RT_BITS: ok = wf_ir_type_bits(ty) != 0u; break;
        case WF_IR_RT_FCONST: ok = wf_ir_type_is_fp(ty) || wf_ir_type_is_vec(ty); break;
        default: ok = false; break;
    }
    return ok;
}

static bool wf_verify_operand_type_ok(uint8_t rule, uint8_t ty, uint8_t result_ty, uint8_t op0_ty)
{
    bool ok = true;
    switch (rule)
    {
        case WF_IR_OT_NONE: ok = true; break;
        case WF_IR_OT_SAME_RESULT: ok = (ty == result_ty); break;
        case WF_IR_OT_SAME_OP0: ok = (ty == op0_ty); break;
        case WF_IR_OT_INT: ok = wf_ir_type_is_int(ty); break;
        case WF_IR_OT_FP: ok = wf_ir_type_is_fp(ty); break;
        case WF_IR_OT_PTR: ok = (ty == WF_IR_TY_PTR); break;
        case WF_IR_OT_I1: ok = (ty == WF_IR_TY_I1); break;
        case WF_IR_OT_I64: ok = (ty == WF_IR_TY_I64); break;
        case WF_IR_OT_I128: ok = (ty == WF_IR_TY_I128); break;
        case WF_IR_OT_AGG: ok = (ty == WF_IR_TY_AGG); break;
        case WF_IR_OT_INT_OR_PTR: ok = wf_ir_type_is_int(ty) || ty == WF_IR_TY_PTR; break;
        case WF_IR_OT_MASK_OR_I64: ok = wf_ir_type_is_mask(ty) || ty == WF_IR_TY_I64; break;
        case WF_IR_OT_STORED_VALUE: ok = (ty != WF_IR_TY_VOID && ty != WF_IR_TY_AGG); break;
        case WF_IR_OT_ATOMIC_VALUE:
            ok = (ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16 || ty == WF_IR_TY_I32 || ty == WF_IR_TY_I64 ||
                  ty == WF_IR_TY_PTR);
            break;
        case WF_IR_OT_NONZERO_BYTES: ok = wf_ir_type_bytes(ty) != 0u; break;
        case WF_IR_OT_INT_WIDER_RESULT:
            ok = wf_ir_type_is_int(ty) && wf_ir_type_bits(ty) > wf_ir_type_bits(result_ty);
            break;
        case WF_IR_OT_INT_NARROWER_RESULT:
            ok = wf_ir_type_is_int(ty) && wf_ir_type_bits(ty) < wf_ir_type_bits(result_ty);
            break;
        case WF_IR_OT_FP_WIDER_RESULT:
            ok = wf_ir_type_is_fp(ty) && wf_ir_type_bits(ty) > wf_ir_type_bits(result_ty);
            break;
        case WF_IR_OT_FP_NARROWER_RESULT:
            ok = wf_ir_type_is_fp(ty) && wf_ir_type_bits(ty) < wf_ir_type_bits(result_ty);
            break;
        case WF_IR_OT_SAME_BITS_RESULT: ok = wf_ir_type_bits(ty) == wf_ir_type_bits(result_ty); break;
        case WF_IR_OT_VEC: ok = wf_ir_type_is_vec(ty); break;
        case WF_IR_OT_MASK: ok = wf_ir_type_is_mask(ty); break;
        default: ok = false; break;
    }
    return ok;
}

// Whether OP, with a result of type TY and a first operand of type FROM, moves a mask as it is or computes with one. All others work on
// integers: one way to write each operation is enough, and what is behind the IR knows no other. A call passes none either.
static bool wf_verify_takes_masks(uint8_t op, uint8_t ty, uint8_t from)
{
    bool takes = false;
    switch (op)
    {
        case WF_IR_OP_UNDEF:
        case WF_IR_OP_ICONST:
        case WF_IR_OP_PHI:
        case WF_IR_OP_PHI2:
        case WF_IR_OP_SELECT:
        case WF_IR_OP_LOAD:
        case WF_IR_OP_STORE:
        case WF_IR_OP_LOAD_ALIGNED_PAGE:
        case WF_IR_OP_VEC_UN:
        case WF_IR_OP_VEC_BIN:
        case WF_IR_OP_VEC_CMP:
        case WF_IR_OP_VEC_TER:
        case WF_IR_OP_VEC_LOAD:
        case WF_IR_OP_VEC_STORE:
        case WF_IR_OP_VEC_GATHER:
        case WF_IR_OP_VEC_MASK: takes = true; break;
        case WF_IR_OP_BITCAST: takes = ty == from; break; // a copy, as of a home that changes
        default: break;
    }
    return takes;
}

// Whether WORD, the low aux word of OP, is one of its operations, on operands of the types FROM, SECOND and THIRD and with a result of type TY. Two
// operands have one type, but for a mask that packs a vector. A comparison's third has its result's (wf_verify_operand_type_ok), a
// blend's is a mask, and the others' has their type too.
static bool wf_verify_vec(uint8_t op, uint8_t ty, uint8_t from, uint8_t second, uint8_t third, uint32_t word)
{
    const uint32_t what = wf_ir_vec_what(word);
    const uint32_t imm = wf_ir_vec_imm(word);
    const bool in_op = what < WF_VEC_COUNT && wf_ir_vec_op(what) == op;
    const uint8_t shape = in_op ? wf_ir_vec_shapes[what] : 0u;
    const uint32_t lane = in_op ? wf_ir_vec_lanes[what] : 0u;
    const bool masks = wf_ir_type_is_mask(ty) && wf_ir_type_is_mask(from);
    const bool vector = ty == WF_IR_TY_V128 || (wf_ir_type_is_vec(ty) && in_op && wf_vi_of_vec[what] != WF_VI_NONE);
    const uint8_t scalar = shape == WF_VEC_SHAPE_TO ? ty : from;
    const bool fp = what == WF_VEC_FROM_FP || what == WF_VEC_TO_FP || what == WF_VEC_SPLATSS || what == WF_VEC_SPLATSD;
    const bool number = fp ? scalar == WF_IR_TY_F32 || scalar == WF_IR_TY_F64 : scalar == WF_IR_TY_I32 || scalar == WF_IR_TY_I64;
    const bool element = wf_ir_type_bytes(scalar) == lane && (fp ? number : wf_ir_type_is_int(scalar) && scalar != WF_IR_TY_I1);
    const bool one_type = op != WF_IR_OP_VEC_BIN || second == from;
    const bool rounds = what == WF_VEC_ROUNDF32 || what == WF_VEC_ROUNDF64;
    bool typed = vector && from == ty;
    switch ((enum WfOptVecShape)shape)
    {
        case WF_VEC_SHAPE_FROM: typed = number && ty == WF_IR_TY_V128; break;
        case WF_VEC_SHAPE_TO: typed = number && from == WF_IR_TY_V128; break;
        case WF_VEC_SHAPE_MASK: typed = ty == WF_IR_TY_I32 && from == WF_IR_TY_V128; break;
        case WF_VEC_SHAPE_SPLAT: typed = vector && element; break;
        case WF_VEC_SHAPE_HALF:
            typed = what == WF_VEC_QUARTER ? ty == WF_IR_TY_V128 && from == WF_IR_TY_V512
                                           : (ty == WF_IR_TY_V128 && from == WF_IR_TY_V256) || (ty == WF_IR_TY_V256 && from == WF_IR_TY_V512);
            break;
        case WF_VEC_SHAPE_CONVERT:
            typed = wf_ir_type_is_vec(ty) && wf_ir_type_is_vec(from) && wf_ir_vec_two_sizes(wf_ir_vec_from_lanes[what], wf_ir_type_bytes(from), lane, wf_ir_type_bytes(ty)) != 0u;
            break;
        case WF_VEC_SHAPE_JOIN: typed = (ty == WF_IR_TY_V256 && from == WF_IR_TY_V128) || (ty == WF_IR_TY_V512 && from == WF_IR_TY_V256); break;
        case WF_VEC_SHAPE_PERM2:
        case WF_VEC_SHAPE_FUSED: typed = typed && third == ty; break;
        case WF_VEC_SHAPE_CMP: typed = ty == wf_ir_mask_type(wf_ir_type_bytes(from) / lane); break;
        case WF_VEC_SHAPE_BLEND: typed = typed && third == wf_ir_mask_type(wf_ir_type_bytes(ty) / lane); break;
        case WF_VEC_SHAPE_KLANES: typed = vector && from == wf_ir_mask_type(wf_ir_type_bytes(ty) / lane); break;
        case WF_VEC_SHAPE_KBITS:
        case WF_VEC_SHAPE_KNOT:
        case WF_VEC_SHAPE_KSHIFT: typed = masks && from == ty; break;
        case WF_VEC_SHAPE_KJOIN: typed = masks && wf_ir_type_bytes(ty) == 2u * wf_ir_type_bytes(from); break;
        case WF_VEC_SHAPE_KSIZE: typed = masks && from != ty; break;
        case WF_VEC_SHAPE_KFROM: typed = wf_ir_type_is_mask(ty) && wf_ir_type_is_int(from) && from != WF_IR_TY_I1 && wf_ir_type_bytes(from) == wf_ir_type_bytes(ty); break;
        case WF_VEC_SHAPE_KTO: typed = wf_ir_type_is_mask(from) && wf_ir_type_is_int(ty) && ty != WF_IR_TY_I1 && wf_ir_type_bytes(from) == wf_ir_type_bytes(ty); break;
        case WF_VEC_SHAPE_KTEST: typed = wf_ir_type_is_mask(from) && ty == WF_IR_TY_I1; break;
        case WF_VEC_SHAPE_PACK: typed = typed && second == wf_ir_mask_type(wf_ir_type_bytes(ty) / lane); break;
        case WF_VEC_SHAPE_LOAD:
        case WF_VEC_SHAPE_STORE:
        case WF_VEC_SHAPE_GATHER:
        case WF_VEC_SHAPE_SCATTER:
        case WF_VEC_SHAPE_COUNT: typed = false; break; // wf_verify_vec_memory
        case WF_VEC_SHAPE_SHUFFLE:
        case WF_VEC_SHAPE_BITS:
        case WF_VEC_SHAPE_LANES:
        case WF_VEC_SHAPE_PICK:
        case WF_VEC_SHAPE_SHIFT:
        case WF_VEC_SHAPE_TABLE:
        case WF_VEC_SHAPE_WHOLE:
        case WF_VEC_SHAPE_SHIFT_BY:
        case WF_VEC_SHAPE_PERM: break;
    }
    return in_op && typed && (one_type || shape == WF_VEC_SHAPE_PACK) && imm <= wf_ir_vec_last_imm(what) && (!rounds || imm >= 8u);
}

// The same for one that reads or writes memory: vectors of type DATA, a gather's or scatter's index of type INDEX, and a mask of type MASK. A k8 is
// the mask of 2, 4 and 8 lanes, so how many it was made for can't be seen.
static bool wf_verify_vec_memory(uint8_t op, uint8_t data, uint8_t index, uint8_t mask, uint32_t word)
{
    const uint32_t what = wf_ir_vec_what(word);
    const bool in_op = what < WF_VEC_COUNT && wf_ir_vec_op(what) == op;
    const uint8_t shape = in_op ? wf_ir_vec_shapes[what] : 0u;
    const bool indexed = shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER;
    const uint32_t lanes = !in_op ? 0u : indexed ? wf_ir_vec_gather_lanes(what, wf_ir_type_bytes(index), wf_ir_type_bytes(data)) : wf_ir_type_bytes(data) / wf_ir_vec_lanes[what];
    return lanes != 0u && mask == wf_ir_mask_type(lanes) && wf_ir_vec_imm(word) <= wf_ir_vec_last_imm(what);
}

// Whether a target with the features ISA has the operation of WORD on a first operand of type FROM and with a result of type TY: an instruction
// has the length of its longest vector. A baseline one is always there, and the few others on 16 bytes are the source's business. Whether the target
// has registers for the types themselves is another question (wf_ir_type_isa).
static bool wf_verify_vec_target(uint32_t word, uint8_t ty, uint8_t from, uint64_t isa)
{
    const uint32_t what = wf_ir_vec_what(word);
    const uint32_t width = wf_ir_type_bytes(wf_ir_type_bytes(from) > wf_ir_type_bytes(ty) ? from : ty);
    return (width <= 16u && wf_ir_vec_sse[what] != 0u) || wf_vi_has_vec(what, width, isa);
}

static inline __attribute__((always_inline)) uint8_t wf_verify_val_ty(const WfOptFunc* fn, uint32_t vid)
{
    return vid < fn->inst_count ? fn->insts[vid].ty
                                : (vid < fn->inst_count + fn->home_count ? fn->home_tys[vid - fn->inst_count]
                                                                         : (uint8_t)WF_IR_TY_VOID);
}

static void wf_verify_check_use_dom(WfOptVerifyResult* res, const WfOptFunc* fn, const WfOptDomTree* dt,
                                    const uint32_t* inst_bb, uint32_t fi, uint32_t use_bb, uint32_t use_iid, uint32_t val_id)
{
    if (res->ok)
    {
        const uint32_t nval = fn->inst_count + fn->home_count;
        if (val_id >= nval)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, use_bb, use_iid, "operand instruction ID out of range");
        }
        else if (wf_verify_val_ty(fn, val_id) == WF_IR_TY_VOID)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, use_bb, use_iid, "operand references a void instruction");
        }
        else if (val_id < fn->inst_count && dt->tin[use_bb] != 0u)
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

// The function that symbol SID names, when the module defines it.
static const WfOptFunc* wf_verify_defined(const WfOptModule* mod, uint32_t sid)
{
    const bool defined = sid < mod->sym_count && mod->syms[sid].kind == WF_IR_SYM_FUNC_DEF && mod->syms[sid].func_idx < mod->func_count;
    return defined ? &mod->funcs[mod->syms[sid].func_idx] : NULL;
}

// Whether a structure of SIZE bytes, UINT32_MAX if that isn't known, is one of the WANTED size that a call or its function describes. An empty
// structure has nothing to pass, and a copy of it one byte.
static bool wf_verify_same_size(uint32_t size, uint64_t wanted)
{
    return size == UINT32_MAX || size == wanted || (wanted == 0u && size == 1u);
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
        else if (inst->op == WF_IR_OP_AGG_LOAD || inst->op == WF_IR_OP_AGG_MAKE || inst->op == WF_IR_OP_AGG_MAKE2)
        {
            result = wf_ir_aux_lo(fn->aux[cur].imm_u64);
            done = true;
        }
        else if (inst->op == WF_IR_OP_CALL)
        {
            const WfOptFunc* const callee = wf_verify_defined(mod, fn->aux[cur].alias_id);
            result = callee != NULL ? callee->ret_agg_size : UINT32_MAX;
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

// A call without a prototype passes what C's default promotions make of its arguments, whatever parameters the old-style
// definition has: undefined when it runs, but a program may have it where it doesn't (C17 6.5.2.2p6).
static void wf_verify_check_direct_call(WfOptVerifyResult* res, const WfOptModule* mod, const WfOptFunc* fn,
                                         uint32_t fi, uint32_t bb, uint32_t iid,
                                         uint32_t sid, uint32_t off, uint32_t cnt, uint8_t ret_ty)
{
    if (res->ok && sid < mod->sym_count)
    {
        const WfOptSymbol* const callee = &mod->syms[sid];
        const bool unprototyped = callee->is_variadic == 0u && (fn->aux[iid].meta & BUSTER_WF_IR_CALL_MAYBE_VARIADIC) != 0u;
        if (wf_verify_sym_has_signature(callee))
        {
            if (callee->param_off > mod->param_used || callee->param_count > mod->param_used - callee->param_off)
            {
                wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid, "call callee parameter metadata out of range");
            }
            else if (!unprototyped && ((callee->is_variadic != 0u) ? (cnt < callee->param_count) : (cnt != callee->param_count)))
            {
                wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid,
                               "call argument count does not match callee signature");
            }
            else if (ret_ty != callee->ret_ty)
            {
                wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid,
                               "call result type does not match callee return type");
            }
            else if (!unprototyped)
            {
                const uint32_t nval = fn->inst_count + fn->home_count;
                for (uint32_t k = 0u; k < callee->param_count && k < cnt && res->ok; k += 1u)
                {
                    const uint32_t av = fn->call_args[off + k];
                    const uint8_t expected = mod->param_tys[callee->param_off + k];
                    if (av >= nval || wf_verify_val_ty(fn, av) != expected)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid,
                                       "call fixed argument type does not match callee signature");
                    }
                    else if (expected == WF_IR_TY_AGG)
                    {
                        const uint32_t actual_sz = wf_verify_value_agg_size(mod, fn, av);
                        const uint32_t expected_sz = mod->param_agg_sizes[callee->param_off + k];
                        if (!wf_verify_same_size(actual_sz, expected_sz))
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

// Why INST can't have the narrow integer type TY for its result, or OP0_TY for its operand; NULL when it can. The bits of a
// register above a narrow value are undefined, and x86-64 has no such division, variable right shift or conversion of 8 or
// 16 bits that leaves them alone, so these take 32 bits or more, as C's promotions give them. An i1 is a byte that is 0 or
// 1, so only operations that keep it so give one (#5947).
static const char* wf_verify_narrow_op(const WfOptFunc* fn, const WfOptInst* inst, uint8_t ty, uint8_t op0_ty)
{
    const char* why = NULL;
    const uint8_t op = inst->op;
    const bool shifts = (op == WF_IR_OP_LSHR || op == WF_IR_OP_ASHR) &&
                        (ty == WF_IR_TY_I1 || inst->op1 >= fn->inst_count || fn->insts[inst->op1].op != WF_IR_OP_ICONST);
    if ((shifts || wf_verify_op_has_trait(op, WF_IR_TR_DIVREM)) && (ty == WF_IR_TY_I1 || ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16))
    {
        why = "division, remainder and right shifts by a variable need 32 bits or more";
    }
    else if ((op == WF_IR_OP_SITOFP || op == WF_IR_OP_UITOFP) &&
             (op0_ty == WF_IR_TY_I1 || op0_ty == WF_IR_TY_I8 || op0_ty == WF_IR_TY_I16))
    {
        why = "a conversion to floating point needs 32 bits or more";
    }
    else if (op == WF_IR_OP_SEXT && op0_ty == WF_IR_TY_I1)
    {
        why = "an i1 has no sign: zero-extend it";
    }
    else if (ty == WF_IR_TY_I1 && (op == WF_IR_OP_ADD || op == WF_IR_OP_SUB || op == WF_IR_OP_MUL || op == WF_IR_OP_SHL ||
                                   op == WF_IR_OP_NEG || op == WF_IR_OP_NOT || op == WF_IR_OP_TRUNC || op == WF_IR_OP_FPTOSI ||
                                   op == WF_IR_OP_FPTOUI || op == WF_IR_OP_PTRTOINT))
    {
        why = "an i1 comes from a comparison, or from and, or and xor of others";
    }
    return why;
}

// A call's descriptors (BUSTER_WF_IR_CALL_ABI_SHIFT) are the aggregate it returns and those it passes, in order, by size and
// class; wf_verify_module_classes compares the classes with those of a callee that the module defines. They are optional
// here: IR without them is valid and can be interpreted, but B2's checker refuses it (#5829).
static void wf_verify_check_call_abi(WfOptVerifyResult* res, const WfOptModule* mod, const WfOptFunc* fn, uint32_t fi, uint32_t bb,
                                     uint32_t iid)
{
    const WfOptInst* const inst = &fn->insts[iid];
    const WfOptInstAux* const aux = &fn->aux[iid];
    const uint32_t first = aux->meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
    const uint32_t count = wf_ir_call_agg_count(fn, inst, aux);
    bool wide = false;
    bool masks = false;
    for (uint32_t k = 0u; k < wf_ir_aux_hi(aux->imm_u64); k += 1u)
    {
        const uint8_t arg_ty = wf_verify_val_ty(fn, fn->call_args[wf_ir_aux_lo(aux->imm_u64) + k]);
        wide = wide || wf_ir_type_is_wide_vec(arg_ty);
        masks = masks || wf_ir_type_is_mask(arg_ty);
    }
    if (masks)
    {
        wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid, "a mask as an argument, which C passes as an integer");
    }
    // An unnamed vector of more than 16 bytes is passed in memory, whatever registers are left (psABI 3.2.3), and only an
    // aggregate's class can say so.
    else if (wide && (aux->meta & BUSTER_WF_IR_CALL_MAYBE_VARIADIC) != 0u)
    {
        wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid, "a vector of more than 16 bytes in a call that may be variadic");
    }
    else if (first != 0u && (count == 0u || (uint64_t)first - 1u + count > fn->const_pool_count))
    {
        wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "call describes aggregates it doesn't have");
    }
    else if (first != 0u)
    {
        const WfOptFunc* const callee = inst->op == WF_IR_OP_CALL_IND ? NULL : wf_verify_defined(mod, aux->alias_id);
        const WfOptConst128* next = &fn->const_pool[first - 1u];
        bool classes = wf_ir_abi_can_be(next->hi, next->lo);
        bool sizes = true;
        bool agree = true;
        if (inst->ty == WF_IR_TY_AGG)
        {
            const bool memory = wf_ir_abi_in_memory((uint32_t)next->hi);
            sizes = callee == NULL || next->lo == callee->ret_agg_size;
            agree = callee == NULL || memory == ((callee->flags & BUSTER_WF_IR_FN_RETURNS_IN_MEMORY) != 0u);
            next += 1u;
        }
        for (uint32_t k = 0u; k < wf_ir_aux_hi(aux->imm_u64); k += 1u)
        {
            const uint32_t arg = fn->call_args[wf_ir_aux_lo(aux->imm_u64) + k];
            if (wf_verify_val_ty(fn, arg) == WF_IR_TY_AGG)
            {
                const uint32_t size = wf_verify_value_agg_size(mod, fn, arg);
                classes = classes && wf_ir_abi_can_be(next->hi, next->lo);
                sizes = sizes && wf_verify_same_size(size, next->lo);
                next += 1u;
            }
        }
        if (!classes || !sizes || !agree)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid,
                           !classes ? "call describes an aggregate by no class it can have"
                           : !sizes ? "call describes an aggregate of another size"
                                    : "call and callee disagree on whether an aggregate comes back in memory");
        }
    }
}

#if defined(__clang__) && defined(__x86_64__) && defined(__ELF__)
#define BUSTER_WF_VERIFY_PROMO_COLD __attribute__((noinline, cold, minsize, section(".wf_opt_promo")))
#else
#define BUSTER_WF_VERIFY_PROMO_COLD __attribute__((noinline, cold))
#endif

static BUSTER_WF_VERIFY_PROMO_COLD void wf_verify_check_agg_op_cold(WfOptVerifyResult* res, const WfOptModule* mod,
                                                                    const WfOptFunc* fn, uint32_t fi, uint32_t bb,
                                                                    uint32_t iid)
{
    const WfOptInst* const inst = &fn->insts[iid];
    const WfOptInstAux* const aux = &fn->aux[iid];
    const uint8_t op = inst->op;
    const uint8_t ty = inst->ty;
    if (op == WF_IR_OP_AGG_GET)
    {
        const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
        const uint32_t hi = wf_ir_aux_hi(aux->imm_u64);
        const uint32_t nb = wf_ir_type_bytes(ty);
        const uint32_t sz = wf_verify_value_agg_size(mod, fn, inst->op0);
        const bool undef_src = inst->op0 < fn->inst_count && fn->insts[inst->op0].op == WF_IR_OP_UNDEF;
        const bool fits = sz == UINT32_MAX || (uint64_t)off + nb <= sz || ((off & 7u) == 0u && off < sz && nb <= 8u);
        if (undef_src || hi != 0u || wf_ir_type_is_mask(ty) || nb == 0u || nb > 64u || !fits)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid,
                           "agg.get requires valid aggregate, offset, and non-mask result type");
        }
    }
    else if (op == WF_IR_OP_AGG_MAKE)
    {
        const uint32_t sz = wf_ir_aux_lo(aux->imm_u64);
        const uint32_t off0 = wf_ir_aux_hi(aux->imm_u64);
        const uint8_t t0 = wf_verify_val_ty(fn, inst->op0);
        const uint32_t b0 = wf_ir_type_bytes(t0);
        const bool off_ok = off0 == 0u || (off0 == 8u && sz > 8u && sz <= 16u && b0 <= 8u);
        if (sz == 0u || sz > 64u || wf_ir_type_is_mask(t0) || b0 == 0u || b0 > 64u || !off_ok)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid,
                           "agg.make requires valid size, offset, and part type");
        }
    }
    else if (op == WF_IR_OP_AGG_MAKE2)
    {
        const uint32_t sz = wf_ir_aux_lo(aux->imm_u64);
        const uint32_t hi = wf_ir_aux_hi(aux->imm_u64);
        const uint8_t t0 = wf_verify_val_ty(fn, inst->op0);
        const uint8_t t1 = wf_verify_val_ty(fn, inst->op1);
        const uint32_t b0 = wf_ir_type_bytes(t0);
        const uint32_t b1 = wf_ir_type_bytes(t1);
        if (sz <= 8u || sz > 16u || hi != 0u || wf_ir_type_is_mask(t0) || wf_ir_type_is_mask(t1) || b0 == 0u ||
            b0 > 8u || b1 == 0u || b1 > 8u)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid,
                           "agg.make2 requires size 9..16 and two <=8-byte part types");
        }
    }
}

// A relocation with SYM_NONE names an address-taken block of a defined function.
// Check once per object, including tables whose addresses occur in many rows.
// During code generation only the current body's blocks are available.
static void wf_verify_relocations(WfOptVerifyResult* res, const WfOptModule* mod, uint32_t si, uint32_t fi)
{
    const WfOptSymbol* const s = &mod->syms[si];
    if ((uint64_t)s->reloc_off + s->reloc_count > mod->reloc_count)
    {
        wf_verify_fail(res, WF_VERIFY_ERR_SYMBOL, fi, 0u, 0u, "global relocations out of range");
    }
    for (uint32_t i = 0u; i < s->reloc_count && res->ok; i += 1u)
    {
        const WfOptGlobalReloc* const r = &mod->relocs[s->reloc_off + i];
        if ((uint64_t)r->byte_off + 8u > s->data_size)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_SYMBOL, fi, 0u, 0u, "global relocation outside its object");
        }
        else if (r->target_sym == BUSTER_WF_IR_SYM_NONE)
        {
            const uint32_t owner = wf_ir_aux_lo((uint64_t)r->addend);
            const uint32_t bb = wf_ir_aux_hi((uint64_t)r->addend);
            const uint32_t f = owner < mod->sym_count ? mod->syms[owner].func_idx : UINT32_MAX;
            if (f >= mod->func_count || mod->syms[owner].kind != WF_IR_SYM_FUNC_DEF || mod->funcs[f].sym_id != owner ||
                (fi != UINT32_MAX && f != fi) || bb >= mod->funcs[f].block_count ||
                (mod->funcs[f].flags & BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB) == 0u ||
                (mod->funcs[f].blocks[bb].flags & BUSTER_WF_BB_ADDR_TAKEN) == 0u)
            {
                wf_verify_fail(res, WF_VERIFY_ERR_SYMBOL, fi, 0u, 0u, "invalid static block address");
            }
        }
        else if (r->target_sym >= mod->sym_count)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_SYMBOL, fi, 0u, 0u, "global relocation target out of range");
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
    else if ((wf_ir_type_isa(ty) & ~fn->isa) != 0u)
    {
        wf_verify_fail(res, WF_VERIFY_ERR_FEATURES, fi, bb, iid, wf_ir_type_is_mask(ty) ? "a mask, which the target has no registers for" : "a vector longer than the target's registers");
    }
    else if (op == WF_IR_OP_VA_ARG && wf_ir_type_is_wide_vec(ty))
    {
        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "va_arg reads a vector of more than 16 bytes as an aggregate");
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
        else if (((fl & (BUSTER_WF_IR_F_FP_CONTRACT_MASK | BUSTER_WF_IR_F_FP_FAST)) != 0u && !wf_verify_op_allows_fp_flags(op)) ||
                 ((fl & BUSTER_WF_IR_F_FP_FENV) != 0u && !wf_ir_fp_row(op, aux->imm_u64)))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "FP contract/fast/fenv flag on non-FP op");
        }
        else if ((fn->flags & BUSTER_WF_IR_FN_FENV) != 0u && (fl & BUSTER_WF_IR_F_FP_FENV) == 0u && wf_ir_fp_row(op, aux->imm_u64))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "unmarked floating-point operation with FENV_ACCESS ON");
        }
        else if ((fl & BUSTER_WF_IR_F_ATOMIC_WEAK) != 0u && !wf_verify_op_allows_atomic_weak(op))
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

    // 2. Table-driven dominance, operand/result-type rules, then the special per-opcode checks (#5679).
    if (res->ok)
    {
        const uint32_t nops = op < WF_IR_OP_COUNT ? (uint32_t)wf_ir_op_operand_count_tbl[op] : 0u;
        const uint8_t rrule = op < WF_IR_OP_COUNT ? wf_ir_op_result_tbl[op] : (uint8_t)WF_IR_RT_NONE;
        const uint32_t orules = op < WF_IR_OP_COUNT ? wf_ir_op_operand_tbl[op] : 0u;
        const uint32_t vals[3] = { inst->op0, inst->op1, inst->op2 };
        bool masks = wf_ir_type_is_mask(ty);
        for (uint32_t k = 0u; k < nops && res->ok; k += 1u)
        {
            wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, vals[k]);
            masks = masks || wf_ir_type_is_mask(wf_verify_val_ty(fn, vals[k]));
        }
        if (res->ok && masks && !wf_verify_takes_masks(op, ty, nops != 0u ? wf_verify_val_ty(fn, vals[0]) : ty))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "a mask in an operation that takes none");
        }
        if (res->ok && !wf_verify_result_type_ok(rrule, ty))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "result type violates opcode rule");
        }
        for (uint32_t k = 0u; k < nops && res->ok; k += 1u)
        {
            const uint8_t orule = (uint8_t)((orules >> (8u * k)) & 0xFFu);
            const uint8_t oty = wf_verify_val_ty(fn, vals[k]);
            const uint8_t op0ty = wf_verify_val_ty(fn, inst->op0);
            if (!wf_verify_operand_type_ok(orule, oty, ty, op0ty))
            {
                wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "operand type violates opcode rule");
            }
        }
        const char* const narrow = res->ok && nops != 0u ? wf_verify_narrow_op(fn, inst, ty, wf_verify_val_ty(fn, inst->op0)) : NULL;
        if (narrow != NULL)
        {
            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, narrow);
        }
    }
    if (res->ok && (op == WF_IR_OP_PARAM || op == WF_IR_OP_VA_ARG || op == WF_IR_OP_RET))
    {
        const uint32_t cls = aux->meta >> BUSTER_WF_IR_ABI_SHIFT;
        const bool agg = (op == WF_IR_OP_RET ? fn->ret_ty : ty) == WF_IR_TY_AGG;
        const uint32_t size = op == WF_IR_OP_RET ? fn->ret_agg_size : op == WF_IR_OP_PARAM ? wf_ir_aux_hi(aux->imm_u64) : wf_ir_aux_lo(aux->imm_u64);
        if (cls != 0u && (!agg || !wf_ir_abi_can_be(cls, size)))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid, "not an aggregate, or no class one can have");
        }
        else if (op == WF_IR_OP_VA_ARG && (wf_ir_abi_base(cls) == WF_IR_ABI_VEC32 || wf_ir_abi_base(cls) == WF_IR_ABI_VEC64))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid, "va_arg of a class that no unnamed argument has");
        }
        // The address that such a value goes to takes the first general register, so the parameters depend on it.
        const bool memory = wf_ir_abi_in_memory(cls);
        if (op == WF_IR_OP_RET && cls != 0u && memory != ((fn->flags & BUSTER_WF_IR_FN_RETURNS_IN_MEMORY) != 0u))
        {
            wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid, "ret's class and the function's in_memory disagree");
        }
    }
    if (res->ok)
    {
        switch (op)
        {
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
            case WF_IR_OP_FCONST:
                if (res->ok && wf_ir_fconst_is_pooled(ty))
                {
                    const uint32_t pieces = wf_ir_fconst_pieces(ty, aux->imm_u64);
                    if ((pieces != 1u && pieces != 2u && pieces != 4u) || 16u * pieces > wf_ir_type_bytes(ty))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "a constant of so many pieces");
                    }
                    else if ((uint64_t)wf_ir_aux_lo(aux->imm_u64) + pieces > fn->const_pool_count)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "const pool index out of range");
                    }
                }
                break;
            case WF_IR_OP_SYMADDR:
                if (res->ok && wf_ir_aux_lo(aux->imm_u64) >= mod->sym_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_SYMBOL, fi, bb, iid, "symaddr references out-of-range symbol");
                }
                break;
            case WF_IR_OP_BLOCKADDR:
                if (res->ok && wf_ir_aux_lo(aux->imm_u64) >= fn->block_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_CFG_EDGE, fi, bb, iid, "blockaddr target BB out of range");
                }
                break;
            case WF_IR_OP_ALLOCA:
                if (inst->op0 != BUSTER_WF_IR_VAL_NONE)
                {
                    wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                    if (res->ok && wf_verify_val_ty(fn, inst->op0) != WF_IR_TY_I64)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "dynamic alloca size must be i64");
                    }
                }
                if (res->ok && !wf_verify_is_pow2_or_zero(wf_ir_aux_hi(aux->imm_u64)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_FLAGS, fi, bb, iid, "alloca align must be power of two");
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
                    const uint32_t nval = fn->inst_count + fn->home_count;
                    const uint32_t vals[2] = { inst->op0, inst->op1 };
                    for (uint32_t k = 0u; k < 2u && res->ok; k += 1u)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(verify_phi_args_checked, 1u);
                        const uint32_t v = vals[k];
                        const uint32_t p = fn->preds[fn->blocks[bb].pred_off + k];
                        if (v >= nval)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "phi2 operand out of range");
                        }
                        else if (wf_verify_val_ty(fn, v) != ty)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "phi2 operand type mismatch");
                        }
                        else if (v < fn->inst_count && dt->tin[bb] != 0u && p < fn->block_count && dt->tin[p] != 0u)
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
                    const uint32_t nval = fn->inst_count + fn->home_count;
                    for (uint32_t k = 0u; k < cnt && res->ok; k += 1u)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(verify_phi_args_checked, 1u);
                        const uint32_t v = fn->phi_args[off + k];
                        const uint32_t p = fn->preds[fn->blocks[bb].pred_off + k];
                        if (v >= nval)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "phi operand out of range");
                        }
                        else if (wf_verify_val_ty(fn, v) != ty)
                        {
                            wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "phi operand type mismatch");
                        }
                        else if (v < fn->inst_count && dt->tin[bb] != 0u && p < fn->block_count && dt->tin[p] != 0u)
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
            case WF_IR_OP_ICMP:
                if (res->ok && wf_ir_aux_lo(aux->imm_u64) >= WF_IR_ICMP_COUNT)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "icmp predicate out of range");
                }
                break;
            case WF_IR_OP_FCMP:
            {
                const uint32_t raw = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t pred = raw & BUSTER_WF_IR_FCMP_PRED_MASK;
                if (res->ok && ((raw & ~(BUSTER_WF_IR_FCMP_PRED_MASK | BUSTER_WF_IR_FCMP_SIGNAL)) != 0u || pred >= WF_IR_FCMP_COUNT))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "fcmp predicate out of range");
                }
                else if (res->ok && (raw & BUSTER_WF_IR_FCMP_SIGNAL) != 0u && (inst->flags & BUSTER_WF_IR_F_FP_FENV) == 0u)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "signalling fcmp requires fenv flag");
                }
                break;
            }
            case WF_IR_OP_LOAD:
            case WF_IR_OP_ATOMIC_LOAD:
                if (res->ok && !wf_verify_is_pow2_or_zero(wf_ir_meta_lo(aux->meta)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "load align must be power of two");
                }
                break;
            case WF_IR_OP_STORE:
            case WF_IR_OP_ATOMIC_STORE:
                if (res->ok && !wf_verify_is_pow2_or_zero(wf_ir_meta_lo(aux->meta)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "store align must be power of two");
                }
                break;
            case WF_IR_OP_MEMCPY:
                wf_verify_piece(res, aux, fi, bb, iid);
                break;
            case WF_IR_OP_AGG_LOAD:
                if (res->ok && wf_ir_aux_lo(aux->imm_u64) == 0u)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "agg.load requires size > 0");
                }
                wf_verify_piece(res, aux, fi, bb, iid);
                break;
            case WF_IR_OP_AGG_STORE:
                if (res->ok && wf_ir_aux_lo(aux->imm_u64) == 0u)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "agg.store requires size > 0");
                }
                else if (res->ok && inst->op1 < fn->inst_count && fn->insts[inst->op1].op == WF_IR_OP_UNDEF)
                {
                    // An aggregate's value is the address of its copy, and this one has none.
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "agg.store of an undefined aggregate, which has no address");
                }
                wf_verify_piece(res, aux, fi, bb, iid);
                break;
            case WF_IR_OP_AGG_GET:
            case WF_IR_OP_AGG_MAKE:
            case WF_IR_OP_AGG_MAKE2:
                if (res->ok)
                {
                    wf_verify_check_agg_op_cold(res, mod, fn, fi, bb, iid);
                }
                break;
            case WF_IR_OP_ATOMIC_RMW:
                if (res->ok)
                {
                    const uint32_t subop = wf_ir_aux_lo(aux->imm_u64);
                    if (subop >= WF_IR_RMW_COUNT || (ty == WF_IR_TY_PTR && subop != WF_IR_RMW_XCHG))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "atomic.rmw operand/type mismatch");
                    }
                }
                break;
            case WF_IR_OP_LOAD_ALIGNED_PAGE:
                if (res->ok)
                {
                    const uint32_t blk_b = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t elem_b = wf_ir_aux_hi(aux->imm_u64);
                    if (blk_b != wf_ir_type_bytes(ty) || !(elem_b == 1u || elem_b == 2u || elem_b == 4u || elem_b == 8u))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid,
                                       "load.aligned_page requires matching block/elem sizes");
                    }
                }
                break;
            case WF_IR_OP_X86_UN:
            case WF_IR_OP_X86_BIN:
            case WF_IR_OP_X86_SYS:
                if (res->ok)
                {
                    const uint32_t word = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t insn = wf_ir_vec_what(word);
                    const bool takes_two = insn > WF_X86_LAST_UN && insn <= WF_X86_LAST_BIN;
                    const bool floats = wf_ir_fp_row(op, word);
                    const uint8_t from = wf_verify_val_ty(fn, inst->op0);
                    const bool fits = op == WF_IR_OP_X86_UN    ? insn <= WF_X86_LAST_UN || floats
                                      : op == WF_IR_OP_X86_BIN ? takes_two
                                                               : insn > WF_X86_LAST_BIN && insn <= WF_X86_LAST_SYS;
                    const bool typed = op == WF_IR_OP_X86_SYS       ? ty == WF_IR_TY_VOID
                                       : !floats                    ? (ty == WF_IR_TY_I32 || ty == WF_IR_TY_I64) && from == ty
                                       : insn == WF_X86_SQRT ? (ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64) && from == ty
                                                                    : ty == WF_IR_TY_I64 && from == (insn == WF_X86_CVTSS2SI ? WF_IR_TY_F32 : WF_IR_TY_F64);
                    if (!fits || !typed || wf_ir_vec_imm(word) > (insn == WF_X86_VPCMPUB ? 7u : 0u))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "no such instruction on these types");
                    }
                }
                break;
            case WF_IR_OP_VEC_UN:
            case WF_IR_OP_VEC_BIN:
            case WF_IR_OP_VEC_CMP:
            case WF_IR_OP_VEC_TER:
                if (res->ok && !wf_verify_vec(op, ty, wf_verify_val_ty(fn, inst->op0), wf_verify_val_ty(fn, inst->op1), wf_verify_val_ty(fn, inst->op2), wf_ir_aux_lo(aux->imm_u64)))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "no such vector operation on these types");
                }
                else if (res->ok && !wf_verify_vec_target(wf_ir_aux_lo(aux->imm_u64), ty, wf_verify_val_ty(fn, inst->op0), fn->isa))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_FEATURES, fi, bb, iid, "a vector operation that the target lacks");
                }
                break;
            case WF_IR_OP_VEC_LOAD:
            case WF_IR_OP_VEC_STORE:
            case WF_IR_OP_VEC_GATHER:
            case WF_IR_OP_VEC_SCATTER:
                if (res->ok)
                {
                    const bool scatters = op == WF_IR_OP_VEC_SCATTER;
                    const uint32_t mask = scatters ? wf_ir_scatter_mask(fn, iid) : op == WF_IR_OP_VEC_LOAD ? inst->op1 : inst->op2;
                    const uint8_t second = wf_verify_val_ty(fn, inst->op1);
                    const uint8_t data = scatters ? wf_verify_val_ty(fn, inst->op2) : op == WF_IR_OP_VEC_STORE ? second : ty;
                    const uint8_t index = scatters || op == WF_IR_OP_VEC_GATHER ? second : (uint8_t)WF_IR_TY_VOID;
                    const uint32_t word = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t width = wf_ir_type_bytes(data) > wf_ir_type_bytes(index) ? wf_ir_type_bytes(data) : wf_ir_type_bytes(index);
                    if (!wf_verify_vec_memory(op, data, index, wf_verify_val_ty(fn, mask), word))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "no such vector access on these types");
                    }
                    else if (!wf_vi_has_vec(wf_ir_vec_what(word), width, fn->isa))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_FEATURES, fi, bb, iid, "a vector access that the target lacks");
                    }
                }
                break;
            case WF_IR_OP_VEXTRACT_LANE:
                if (res->ok)
                {
                    const uint32_t lane = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t elem = wf_ir_aux_hi(aux->imm_u64);
                    const uint8_t vty = wf_verify_val_ty(fn, inst->op0);
                    if (!wf_ir_type_is_vec(vty) || elem == 0u || wf_ir_type_bytes(ty) != elem ||
                        (lane + 1u) * elem > wf_ir_type_bytes(vty))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "vextract lane/elem out of bounds");
                    }
                }
                break;
            case WF_IR_OP_VINSERT_LANE:
                if (res->ok)
                {
                    const uint32_t lane = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t elem = wf_ir_aux_hi(aux->imm_u64);
                    if (elem == 0u || wf_ir_type_bytes(wf_verify_val_ty(fn, inst->op1)) != elem ||
                        (lane + 1u) * elem > wf_ir_type_bytes(ty))
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "vinsert lane/elem mismatch");
                    }
                }
                break;
            case WF_IR_OP_SYSCALL:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                if (cnt == 0u || cnt > BUSTER_WF_IR_SYSCALL_ARGS || aux->meta != 0u)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, bb, iid, "a system call has a number and up to six arguments, and no convention but the kernel's");
                }
                else if ((uint64_t)off + cnt > fn->call_arg_count)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_OPERAND_RANGE, fi, bb, iid, "syscall arg range out of bounds");
                }
                for (uint32_t k = 0u; k < cnt && res->ok; k += 1u)
                {
                    const uint32_t arg = fn->call_args[off + k];
                    wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, arg);
                    if (res->ok && wf_verify_val_ty(fn, arg) != WF_IR_TY_I64)
                    {
                        wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "a system call's number and arguments are i64");
                    }
                }
                break;
            }
            case WF_IR_OP_X86_NUL:
                if (res->ok && (aux->imm_u64 <= WF_X86_LAST_SYS || aux->imm_u64 > WF_X86_LAST_NUL))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "no such instruction without operands");
                }
                break;
            case WF_IR_OP_INLINE_ASM:
                if (res->ok && aux->imm_u64 != 0u && (aux->imm_u64 <= WF_X86_LAST_NUL || aux->imm_u64 > WF_X86_LAST_ASM))
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, bb, iid, "a statement with an instruction that has operands or a value");
                }
                break;
            case WF_IR_OP_CALL:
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
                    if (res->ok)
                    {
                        wf_verify_check_call_abi(res, mod, fn, fi, bb, iid);
                    }
                }
                break;
            }
            case WF_IR_OP_CALL_IND:
            {
                wf_verify_check_use_dom(res, fn, dt, inst_bb, fi, bb, iid, inst->op0);
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                if (res->ok && wf_verify_val_ty(fn, inst->op0) != WF_IR_TY_PTR)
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
                    if (res->ok)
                    {
                        wf_verify_check_call_abi(res, mod, fn, fi, bb, iid);
                    }
                }
                break;
            }
            case WF_IR_OP_INDIRECT_BR:
                if (res->ok)
                {
                    const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                    if (ty != WF_IR_TY_VOID || wf_verify_val_ty(fn, inst->op0) != WF_IR_TY_PTR || cnt == 0u ||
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
                    if (res->ok && wf_verify_val_ty(fn, inst->op0) != fn->ret_ty)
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
    else if (wf_ir_type_is_mask(fn->ret_ty))
    {
        wf_verify_fail(&res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, 0u, 0u, "a mask as a function's result, which C returns as an integer");
    }
    for (uint32_t k = 0u; k < fn->param_count && res.ok; k += 1u)
    {
        if (wf_ir_type_is_mask(mod->param_tys[fn->param_off + k]))
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, 0u, k, "a mask as a parameter, which C passes as an integer");
        }
        else if ((wf_ir_type_isa(mod->param_tys[fn->param_off + k]) & ~fn->isa) != 0u)
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_FEATURES, fi, 0u, k, "a parameter longer than the target's registers");
        }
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
        // A block that a pass has merged into another one has no rows, and nothing leads to it.
        const bool gone = blk->inst_count == 0u && b != 0u && blk->pred_count == 0u && blk->succ_count == 0u && blk->hw_count == 0u;
        if ((blk->inst_count == 0u && !gone) || blk->inst_off != expected_off || blk->inst_off + blk->inst_count > ni ||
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

        bool mask_waits = false; // a vec.mask for its scatter
        for (uint32_t i = 0u; i < blk->inst_count && res.ok; i += 1u)
        {
            const uint32_t iid = blk->inst_off + i;
            const uint8_t op = fn->insts[iid].op;
            const bool is_last = (i + 1u == blk->inst_count);
            if (op == WF_IR_OP_VEC_SCATTER ? !mask_waits : mask_waits && !wf_ir_may_split_scatter(op))
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_SCATTER_PAIR, fi, b, iid, mask_waits ? "an operation between a scatter's mask and its scatter, or no scatter" : "a scatter without a mask");
            }
            mask_waits = op == WF_IR_OP_VEC_MASK || (mask_waits && op != WF_IR_OP_VEC_SCATTER);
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
    // A merged block's slots are nobody's, and a block may have lost some of its last ones.
    for (uint32_t b = 0u; b < nb && res.ok; b += 1u)
    {
        for (uint32_t p = fn->blocks[b].pred_off; p < fn->blocks[b].pred_off + fn->blocks[b].pred_count && res.ok; p += 1u)
        {
            if (pred_slot_hit[p] == 0u)
            {
                wf_verify_fail(&res, WF_VERIFY_ERR_EDGE_ORDINAL, fi, b, 0u, "unmatched predecessor slot in preds[]");
            }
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
            uint32_t* hw_seen = NULL;
            if (fn->home_count > 0u)
            {
                hw_seen = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)fn->home_count * sizeof(uint32_t), 64u);
                if (hw_seen == NULL)
                {
                    wf_verify_fail(&res, WF_VERIFY_ERR_OOM, fi, 0u, 0u, "failed to allocate home_write stamp table");
                }
                else
                {
                    BUSTER_WF_OPT_METRIC_MAX(verify_scratch_peak_bytes, scratch->used);
                }
            }
            for (uint32_t h = 0u; h < fn->home_count && res.ok; h += 1u)
            {
                if (fn->home_tys[h] == WF_IR_TY_VOID || fn->home_tys[h] >= WF_IR_TY_COUNT)
                {
                    wf_verify_fail(&res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, 0u, h, "home has void or invalid type");
                }
                else if ((wf_ir_type_isa(fn->home_tys[h]) & ~fn->isa) != 0u)
                {
                    wf_verify_fail(&res, WF_VERIFY_ERR_FEATURES, fi, 0u, h, "a home for a value that the target has no registers for");
                }
            }
            const uint32_t nval = ni + fn->home_count;
            for (uint32_t b = 0u; b < nb && res.ok; b += 1u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t i = 0u; i < blk->inst_count && res.ok; i += 1u)
                {
                    BUSTER_WF_OPT_METRIC_ADD(verify_insts_checked, 1u);
                    wf_verify_check_inst_types_and_flags(&res, mod, fn, &dt, inst_bb, fi, b, blk->inst_off + i);
                }
                if (res.ok && (blk->hw_off > fn->home_write_count || blk->hw_count > fn->home_write_count - blk->hw_off))
                {
                    wf_verify_fail(&res, WF_VERIFY_ERR_OPERAND_RANGE, fi, b, blk->inst_off, "block home_writes out of range");
                }
                const uint32_t hw_stamp = b + 1u;
                for (uint32_t k = 0u; k < blk->hw_count && res.ok; k += 1u)
                {
                    BUSTER_WF_OPT_METRIC_ADD(verify_home_writes_checked, 1u);
                    const WfOptHomeWrite hw = fn->home_writes[blk->hw_off + k];
                    if (hw.home >= fn->home_count || hw.val >= nval)
                    {
                        wf_verify_fail(&res, WF_VERIFY_ERR_OPERAND_RANGE, fi, b, blk->inst_off,
                                       "home_write home or value out of range");
                    }
                    else if (hw_seen[hw.home] == hw_stamp)
                    {
                        wf_verify_fail(&res, WF_VERIFY_ERR_OPERAND_RANGE, fi, b, blk->inst_off,
                                       "duplicate home_write to same home in block");
                    }
                    else if (wf_verify_val_ty(fn, hw.val) != fn->home_tys[hw.home])
                    {
                        wf_verify_fail(&res, WF_VERIFY_ERR_TYPE_MISMATCH, fi, b, blk->inst_off,
                                       "home_write value type disagrees with home type");
                    }
                    else if (hw.val < ni && dt.tin[b] != 0u && !wf_opt_dom_dominates(&dt, inst_bb[hw.val], b))
                    {
                        wf_verify_fail(&res, WF_VERIFY_ERR_DOMINANCE, fi, b, blk->inst_off,
                                       "home_write value does not dominate block exit");
                    }
                    else
                    {
                        hw_seen[hw.home] = hw_stamp;
                    }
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

// Both sides of a call within the module pass and return each aggregate by one class, so in the same registers: INTEGER twice
// and SSE twice have one size. RETURNED has each function's class, which its return sites share, and TAKEN each parameter's,
// where the function reads it; WF_IR_ABI_NONE is one that the IR doesn't say. Every function has passed its own checks.
static void wf_verify_module_classes(WfOptVerifyResult* res, const WfOptModule* mod, uint8_t* returned, uint8_t* taken)
{
    for (uint32_t fi = 0u; fi < mod->func_count && res->ok; fi += 1u)
    {
        const WfOptFunc* const fn = &mod->funcs[fi];
        bool first = true;
        for (uint32_t i = 0u; i < fn->blocks[0].inst_count; i += 1u)
        {
            if (fn->insts[i].op == WF_IR_OP_PARAM)
            {
                taken[fn->param_off + wf_ir_aux_lo(fn->aux[i].imm_u64)] = (uint8_t)(fn->aux[i].meta >> BUSTER_WF_IR_ABI_SHIFT);
            }
        }
        for (uint32_t b = 0u; b < fn->block_count && fn->ret_ty == WF_IR_TY_AGG && res->ok; b += 1u)
        {
            const uint32_t last = fn->blocks[b].inst_off + fn->blocks[b].inst_count - 1u;
            if (fn->insts[last].op == WF_IR_OP_RET)
            {
                const uint8_t cls = (uint8_t)(fn->aux[last].meta >> BUSTER_WF_IR_ABI_SHIFT);
                if (!first && cls != returned[fi])
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, b, last, "a function returns its aggregate by two classes");
                }
                returned[fi] = cls;
                first = false;
            }
        }
    }
    for (uint32_t fi = 0u; fi < mod->func_count && res->ok; fi += 1u)
    {
        const WfOptFunc* const fn = &mod->funcs[fi];
        for (uint32_t i = 0u; i < fn->inst_count && res->ok; i += 1u)
        {
            const WfOptInst* const inst = &fn->insts[i];
            const WfOptInstAux* const aux = &fn->aux[i];
            const bool direct = inst->op == WF_IR_OP_CALL;
            const uint32_t described = direct ? aux->meta >> BUSTER_WF_IR_CALL_ABI_SHIFT : 0u;
            const WfOptFunc* const callee = described != 0u ? wf_verify_defined(mod, aux->alias_id) : NULL;
            if (callee != NULL)
            {
                const WfOptConst128* next = &fn->const_pool[described - 1u];
                bool agree = true;
                if (inst->ty == WF_IR_TY_AGG)
                {
                    const uint8_t cls = returned[callee - mod->funcs];
                    agree = cls == WF_IR_ABI_NONE || next->hi == cls;
                    next += 1u;
                }
                for (uint32_t k = 0u; k < wf_ir_aux_hi(aux->imm_u64); k += 1u)
                {
                    if (wf_verify_val_ty(fn, fn->call_args[wf_ir_aux_lo(aux->imm_u64) + k]) == WF_IR_TY_AGG)
                    {
                        const uint8_t cls = k < callee->param_count ? taken[callee->param_off + k] : (uint8_t)WF_IR_ABI_NONE;
                        agree = agree && (cls == WF_IR_ABI_NONE || next->hi == cls);
                        next += 1u;
                    }
                }
                if (!agree)
                {
                    wf_verify_fail(res, WF_VERIFY_ERR_CALL_SIGNATURE, fi, 0u, i, "call and callee pass or return an aggregate by different classes");
                }
            }
        }
    }
}

static WfOptVerifyResult wf_opt_verify_module(WfOptIrArena* scratch, const WfOptModule* mod)
{
    WfOptVerifyResult res;
    memset(&res, 0, sizeof(res));
    res.ok = true;
    for (uint32_t si = 0u; si < mod->sym_count && res.ok; si += 1u)
    {
        if (mod->syms[si].reloc_count != 0u)
        {
            wf_verify_relocations(&res, mod, si, UINT32_MAX);
        }
    }
    for (uint32_t fi = 0u; fi < mod->func_count && res.ok; fi += 1u)
    {
        res = wf_opt_verify_func(scratch, mod, fi);
    }
    if (res.ok)
    {
        const size_t saved_used = scratch->used;
        uint8_t* const returned = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)mod->func_count + 1u, 64u);
        uint8_t* const taken = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)mod->param_used + 1u, 64u);
        if (returned == NULL || taken == NULL)
        {
            wf_verify_fail(&res, WF_VERIFY_ERR_OOM, 0u, 0u, 0u, "verifier scratch arena exhausted");
        }
        else
        {
            wf_verify_module_classes(&res, mod, returned, taken);
        }
        scratch->used = saved_used;
    }
    return res;
}
