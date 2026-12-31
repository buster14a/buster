// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Deterministic canonical textual IR printer & parser (#5520, #5523 Opt-2.1, #5524 Opt-3.1):
//   - wf_opt_print_ir: deterministic canonical textual output (exact hex FP bits for NaN/-0.0/f80).
//   - wf_opt_parse_ir: iterative two-pass lossless parser supporting hand-authored fixtures & negative tests.
// Zero recursion, single return per function, zero goto, zero extra glibc calls.
#pragma once

#include <buster/compiler/opt/ir.c>

// ---------------------------------------------------------------------------
// 1. Canonical Textual IR Printer (wf_opt_print_ir)
// ---------------------------------------------------------------------------

typedef struct WfIrOutBuf WfIrOutBuf;
struct WfIrOutBuf
{
    char* data;
    size_t used;
    size_t cap;
    uint32_t fn_inst_count;
    uint32_t fn_home_count;
    bool overflow;
};

static __attribute__((noinline)) void wf_ir_out_str(WfIrOutBuf* ob, const char* s, size_t len)
{
    if (!ob->overflow)
    {
        if (len + 1u <= ob->cap && ob->used <= ob->cap - len - 1u)
        {
            if (len != 0u)
            {
                memcpy(ob->data + ob->used, s, len);
            }
            ob->used += len;
            ob->data[ob->used] = '\0';
        }
        else
        {
            ob->overflow = true;
        }
    }
}

static __attribute__((noinline)) void wf_ir_out_cstr(WfIrOutBuf* ob, const char* s)
{
    wf_ir_out_str(ob, s, strlen(s));
}

static __attribute__((noinline)) void wf_ir_out_u64(WfIrOutBuf* ob, uint64_t v)
{
    char buf[32];
    uint32_t n = 0u;
    if (v == 0u)
    {
        buf[n++] = '0';
    }
    else
    {
        while (v != 0u)
        {
            buf[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    char rev[32];
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        rev[i] = buf[n - 1u - i];
    }
    wf_ir_out_str(ob, rev, n);
}

static __attribute__((noinline)) void wf_ir_out_i64(WfIrOutBuf* ob, int64_t v)
{
    if (v < 0)
    {
        wf_ir_out_str(ob, "-", 1u);
        const uint64_t mag = (uint64_t)(-(v + 1)) + 1u;
        wf_ir_out_u64(ob, mag);
    }
    else
    {
        wf_ir_out_u64(ob, (uint64_t)v);
    }
}

static __attribute__((noinline)) void wf_ir_out_hex64(WfIrOutBuf* ob, uint64_t v)
{
    static const char hex[17] = "0123456789abcdef";
    char buf[20];
    buf[0] = '0';
    buf[1] = 'x';
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        buf[2u + i] = hex[(v >> (60u - i * 4u)) & 0xFu];
    }
    wf_ir_out_str(ob, buf, 18u);
}

static __attribute__((noinline)) void wf_ir_out_hex_byte(WfIrOutBuf* ob, uint8_t b)
{
    static const char hex[17] = "0123456789abcdef";
    char pair[2];
    pair[0] = hex[b >> 4];
    pair[1] = hex[b & 0xFu];
    wf_ir_out_str(ob, pair, 2u);
}

static __attribute__((noinline)) void wf_ir_out_val(WfIrOutBuf* ob, uint32_t id)
{
    if (ob->fn_home_count != 0u && id >= ob->fn_inst_count && id - ob->fn_inst_count < ob->fn_home_count)
    {
        wf_ir_out_str(ob, "%h", 2u);
        wf_ir_out_u64(ob, (uint64_t)(id - ob->fn_inst_count));
    }
    else
    {
        wf_ir_out_str(ob, "%", 1u);
        wf_ir_out_u64(ob, (uint64_t)id);
    }
}

static __attribute__((noinline)) void wf_ir_out_bb_edge(WfIrOutBuf* ob, uint32_t bb, uint32_t ord)
{
    wf_ir_out_str(ob, "bb", 2u);
    wf_ir_out_u64(ob, (uint64_t)bb);
    if (ord != UINT32_MAX)
    {
        wf_ir_out_str(ob, "#", 1u);
        wf_ir_out_u64(ob, (uint64_t)ord);
    }
}

static __attribute__((noinline)) void wf_ir_out_sym(WfIrOutBuf* ob, const WfOptModule* mod, uint32_t sym_id)
{
    wf_ir_out_str(ob, "@", 1u);
    if (sym_id < mod->sym_count)
    {
        const WfOptSymbol* const s = &mod->syms[sym_id];
        wf_ir_out_str(ob, mod->str_pool + s->name_off, s->name_len);
    }
    else
    {
        wf_ir_out_cstr(ob, "INVALID_SYM");
    }
}

static __attribute__((noinline)) void wf_ir_out_flags(WfIrOutBuf* ob, uint16_t flags)
{
    if ((flags & BUSTER_WF_IR_F_NSW) != 0u)
    {
        wf_ir_out_cstr(ob, ".nsw");
    }
    if ((flags & BUSTER_WF_IR_F_NUW) != 0u)
    {
        wf_ir_out_cstr(ob, ".nuw");
    }
    if ((flags & BUSTER_WF_IR_F_WRAP) != 0u)
    {
        wf_ir_out_cstr(ob, ".wrap");
    }
    if ((flags & BUSTER_WF_IR_F_EXACT) != 0u)
    {
        wf_ir_out_cstr(ob, ".exact");
    }
    if ((flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
    {
        wf_ir_out_cstr(ob, ".volatile");
    }
    const uint8_t mo = wf_ir_get_mo(flags);
    if (mo != WF_IR_MO_NONE && mo < WF_IR_MO_COUNT)
    {
        wf_ir_out_str(ob, ".", 1u);
        wf_ir_out_cstr(ob, wf_ir_mo_names[mo]);
    }
    const uint8_t fpc = wf_ir_get_fp_contract(flags);
    if (fpc == 1u)
    {
        wf_ir_out_cstr(ob, ".fp_off");
    }
    else if (fpc == 2u)
    {
        wf_ir_out_cstr(ob, ".fp_fast_contract");
    }
    if ((flags & BUSTER_WF_IR_F_FP_FAST) != 0u)
    {
        wf_ir_out_cstr(ob, ".fast");
    }
    if ((flags & BUSTER_WF_IR_F_FP_FENV) != 0u)
    {
        wf_ir_out_cstr(ob, ".fenv");
    }
    if ((flags & BUSTER_WF_IR_F_RANGE_PROVED) != 0u)
    {
        wf_ir_out_cstr(ob, ".range");
    }
    if ((flags & BUSTER_WF_IR_F_ATOMIC_WEAK) != 0u)
    {
        wf_ir_out_cstr(ob, ".weak");
    }
    if ((flags & BUSTER_WF_IR_F_STATIC_EXTENT) != 0u)
    {
        wf_ir_out_cstr(ob, ".static_extent");
    }
    if ((flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u)
    {
        wf_ir_out_cstr(ob, ".helper");
    }
}

// The class of an aggregate parameter, return value or variable argument (BUSTER_WF_IR_ABI_SHIFT).
static void wf_ir_out_piece(WfIrOutBuf* ob, uint64_t imm)
{
    if (wf_ir_aux_hi(imm) != 0u)
    {
        wf_ir_out_cstr(ob, " piece ");
        wf_ir_out_u64(ob, wf_ir_aux_hi(imm));
    }
}

static void wf_ir_out_abi(WfIrOutBuf* ob, uint32_t meta)
{
    if ((meta >> BUSTER_WF_IR_ABI_SHIFT) != 0u)
    {
        wf_ir_out_cstr(ob, " abi ");
        wf_ir_out_u64(ob, (uint64_t)(meta >> BUSTER_WF_IR_ABI_SHIFT));
    }
}

// What a call's meta says: `variadic`, `signed` and the arguments extended with their sign, and `abi` with the size and
// class of the aggregate it returns and of each it passes.
static void wf_ir_out_call_abi(WfIrOutBuf* ob, const WfOptFunc* fn, const WfOptInst* inst, const WfOptInstAux* aux)
{
    const uint32_t signs = (aux->meta >> BUSTER_WF_IR_CALL_SIGNED_SHIFT) & BUSTER_WF_IR_CALL_SIGNED_MASK;
    const uint32_t first = aux->meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
    wf_ir_out_cstr(ob, (aux->meta & BUSTER_WF_IR_CALL_MAYBE_VARIADIC) != 0u ? " variadic" : "");
    wf_ir_out_cstr(ob, (aux->meta & BUSTER_WF_IR_CALL_KNOWN_PURE) != 0u ? " pure" : "");
    if (signs != 0u)
    {
        wf_ir_out_cstr(ob, " signed ");
        wf_ir_out_u64(ob, (uint64_t)signs);
    }
    const uint32_t described = first != 0u ? wf_ir_call_agg_count(fn, inst, aux) : 0u;
    for (uint32_t k = 0u; k < described && first - 1u + k < fn->const_pool_count; k += 1u)
    {
        wf_ir_out_cstr(ob, k == 0u ? " abi " : ", ");
        wf_ir_out_u64(ob, fn->const_pool[first - 1u + k].lo);
        wf_ir_out_cstr(ob, ":");
        wf_ir_out_u64(ob, fn->const_pool[first - 1u + k].hi);
    }
}

static void wf_ir_print_inst(WfIrOutBuf* ob, const WfOptModule* mod, const WfOptFunc* fn, uint32_t iid)
{
    const WfOptInst* const inst = &fn->insts[iid];
    const WfOptInstAux* const aux = &fn->aux[iid];
    wf_ir_out_cstr(ob, "  ");
    if (inst->ty != WF_IR_TY_VOID)
    {
        wf_ir_out_val(ob, iid);
        wf_ir_out_str(ob, ":", 1u);
        wf_ir_out_cstr(ob, inst->ty < WF_IR_TY_COUNT ? wf_ir_type_names[inst->ty] : "badty");
        wf_ir_out_cstr(ob, " = ");
    }
    wf_ir_out_cstr(ob, inst->op < WF_IR_OP_COUNT ? wf_ir_op_names[inst->op] : "badop");
    wf_ir_out_flags(ob, inst->flags);

    if (inst->op < WF_IR_OP_COUNT && (wf_ir_op_traits[inst->op] & WF_IR_TR_PLAIN_TEXT) != 0u)
    {
        const uint32_t nops = (uint32_t)wf_ir_op_operand_count_tbl[inst->op];
        const uint32_t vals[3] = { inst->op0, inst->op1, inst->op2 };
        for (uint32_t k = 0u; k < nops; k += 1u)
        {
            if (k == 0u)
            {
                wf_ir_out_str(ob, " ", 1u);
            }
            else
            {
                wf_ir_out_cstr(ob, ", ");
            }
            wf_ir_out_val(ob, vals[k]);
        }
        wf_ir_out_piece(ob, inst->op == WF_IR_OP_MEMCPY ? aux->imm_u64 : 0u);
    }
    else
    {
        switch (inst->op)
        {
            case WF_IR_OP_PARAM:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                if (inst->ty == WF_IR_TY_AGG)
                {
                    wf_ir_out_cstr(ob, " size ");
                    wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_hi(aux->imm_u64));
                }
                wf_ir_out_abi(ob, aux->meta);
                break;
            case WF_IR_OP_ICONST:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_hex64(ob, aux->imm_u64);
                break;
            case WF_IR_OP_FCONST:
                wf_ir_out_str(ob, " ", 1u);
                if (wf_ir_fconst_is_pooled(inst->ty))
                {
                    const uint32_t pieces = wf_ir_fconst_pieces(inst->ty, aux->imm_u64);
                    for (uint32_t k = 0u; k < pieces && k < 4u; k += 1u)
                    {
                        const uint32_t cidx = wf_ir_aux_lo(aux->imm_u64) + k;
                        const uint64_t lo = cidx < fn->const_pool_count ? fn->const_pool[cidx].lo : 0u;
                        const uint64_t hi = cidx < fn->const_pool_count ? fn->const_pool[cidx].hi : 0u;
                        wf_ir_out_str(ob, " ", k != 0u ? 1u : 0u);
                        wf_ir_out_hex64(ob, lo);
                        wf_ir_out_str(ob, " ", 1u);
                        wf_ir_out_hex64(ob, hi);
                    }
                }
                else
                {
                    wf_ir_out_hex64(ob, aux->imm_u64);
                }
                break;
            case WF_IR_OP_SYMADDR:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_sym(ob, mod, wf_ir_aux_lo(aux->imm_u64));
                break;
            case WF_IR_OP_BLOCKADDR:
                wf_ir_out_cstr(ob, " bb");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                break;
            case WF_IR_OP_ALLOCA:
                if (inst->op0 != BUSTER_WF_IR_VAL_NONE)
                {
                    wf_ir_out_cstr(ob, " dyn ");
                    wf_ir_out_val(ob, inst->op0);
                }
                wf_ir_out_cstr(ob, " size ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                wf_ir_out_cstr(ob, " align ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_hi(aux->imm_u64));
                if (wf_ir_meta_hi(aux->meta) != 0u)
                {
                    wf_ir_out_cstr(ob, " page_end");
                }
                break;
            case WF_IR_OP_PHI2:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                break;
            case WF_IR_OP_PHI:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                wf_ir_out_str(ob, " ", 1u);
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    if (k != 0u)
                    {
                        wf_ir_out_cstr(ob, ", ");
                    }
                    wf_ir_out_val(ob, off + k < fn->phi_arg_count ? fn->phi_args[off + k] : BUSTER_WF_IR_VAL_NONE);
                }
                break;
            }
            case WF_IR_OP_ICMP:
            {
                const uint32_t pred = wf_ir_aux_lo(aux->imm_u64);
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_cstr(ob, pred < WF_IR_ICMP_COUNT ? wf_ir_icmp_names[pred] : "badpred");
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                break;
            }
            case WF_IR_OP_FCMP:
            {
                const uint32_t raw = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t pred = raw & BUSTER_WF_IR_FCMP_PRED_MASK;
                wf_ir_out_str(ob, " ", 1u);
                if ((raw & BUSTER_WF_IR_FCMP_SIGNAL) != 0u && pred < WF_IR_FCMP_COUNT)
                {
                    wf_ir_out_str(ob, "s", 1u);
                }
                wf_ir_out_cstr(ob, pred < WF_IR_FCMP_COUNT ? wf_ir_fcmp_names[pred] : "badpred");
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                break;
            }
            case WF_IR_OP_VA_ARG:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                if (inst->ty == WF_IR_TY_AGG)
                {
                    wf_ir_out_cstr(ob, " size ");
                    wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                }
                wf_ir_out_abi(ob, aux->meta);
                break;
            case WF_IR_OP_LOAD:
            case WF_IR_OP_ATOMIC_LOAD:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, " align ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_meta_lo(aux->meta));
                wf_ir_out_cstr(ob, " alias ");
                wf_ir_out_u64(ob, (uint64_t)aux->alias_id);
                break;
            case WF_IR_OP_STORE:
            case WF_IR_OP_ATOMIC_STORE:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                wf_ir_out_cstr(ob, " align ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_meta_lo(aux->meta));
                wf_ir_out_cstr(ob, " alias ");
                wf_ir_out_u64(ob, (uint64_t)aux->alias_id);
                break;
            case WF_IR_OP_AGG_LOAD:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, " size ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                wf_ir_out_piece(ob, aux->imm_u64);
                wf_ir_out_cstr(ob, " align ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_meta_lo(aux->meta));
                wf_ir_out_cstr(ob, " alias ");
                wf_ir_out_u64(ob, (uint64_t)aux->alias_id);
                break;
            case WF_IR_OP_AGG_STORE:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                wf_ir_out_cstr(ob, " size ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                wf_ir_out_piece(ob, aux->imm_u64);
                wf_ir_out_cstr(ob, " align ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_meta_lo(aux->meta));
                wf_ir_out_cstr(ob, " alias ");
                wf_ir_out_u64(ob, (uint64_t)aux->alias_id);
                break;
            case WF_IR_OP_AGG_GET:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                break;
            case WF_IR_OP_AGG_MAKE:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                if (wf_ir_aux_hi(aux->imm_u64) != 0u)
                {
                    wf_ir_out_cstr(ob, " off ");
                    wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_hi(aux->imm_u64));
                }
                wf_ir_out_cstr(ob, " size ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                break;
            case WF_IR_OP_AGG_MAKE2:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                wf_ir_out_cstr(ob, " size ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                break;
            case WF_IR_OP_ATOMIC_RMW:
            {
                const uint32_t rmw = wf_ir_aux_lo(aux->imm_u64);
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_cstr(ob, rmw < WF_IR_RMW_COUNT ? wf_ir_rmw_names[rmw] : "badrmw");
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                wf_ir_out_cstr(ob, " align ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_meta_lo(aux->meta));
                wf_ir_out_cstr(ob, " alias ");
                wf_ir_out_u64(ob, (uint64_t)aux->alias_id);
                break;
            }
            case WF_IR_OP_ATOMIC_CAS:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op2);
                wf_ir_out_cstr(ob, " align ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_meta_lo(aux->meta));
                wf_ir_out_cstr(ob, " alias ");
                wf_ir_out_u64(ob, (uint64_t)aux->alias_id);
                break;
            case WF_IR_OP_LOAD_ALIGNED_PAGE:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op2);
                wf_ir_out_cstr(ob, " block ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                wf_ir_out_cstr(ob, " elem ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_hi(aux->imm_u64));
                wf_ir_out_cstr(ob, " alias ");
                wf_ir_out_u64(ob, (uint64_t)aux->alias_id);
                break;
            case WF_IR_OP_X86_UN:
            case WF_IR_OP_X86_BIN:
            case WF_IR_OP_X86_SYS:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_cstr(ob, wf_ir_vec_what(wf_ir_aux_lo(aux->imm_u64)) < WF_X86_COUNT ? wf_ir_x86_names[wf_ir_vec_what(wf_ir_aux_lo(aux->imm_u64))] : "badinsn");
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                if (inst->op == WF_IR_OP_X86_BIN)
                {
                    wf_ir_out_cstr(ob, ", ");
                    wf_ir_out_val(ob, inst->op1);
                }
                if (wf_ir_vec_what(wf_ir_aux_lo(aux->imm_u64)) == WF_X86_VPCMPUB)
                {
                    wf_ir_out_cstr(ob, " imm ");
                    wf_ir_out_u64(ob, (uint64_t)wf_ir_vec_imm(wf_ir_aux_lo(aux->imm_u64)));
                }
                break;
            case WF_IR_OP_INLINE_ASM:
                if (aux->imm_u64 != 0u)
                {
                    wf_ir_out_str(ob, " ", 1u);
                    wf_ir_out_cstr(ob, aux->imm_u64 < WF_X86_COUNT ? wf_ir_x86_names[aux->imm_u64] : "badinsn");
                }
                break;
            case WF_IR_OP_X86_NUL:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_cstr(ob, wf_ir_aux_lo(aux->imm_u64) < WF_X86_COUNT ? wf_ir_x86_names[wf_ir_aux_lo(aux->imm_u64)] : "badinsn");
                break;
            case WF_IR_OP_VEC_UN:
            case WF_IR_OP_VEC_BIN:
            case WF_IR_OP_VEC_CMP:
            case WF_IR_OP_VEC_TER:
            case WF_IR_OP_VEC_LOAD:
            case WF_IR_OP_VEC_STORE:
            case WF_IR_OP_VEC_GATHER:
            case WF_IR_OP_VEC_SCATTER:
            {
                const uint32_t what = wf_ir_vec_what(wf_ir_aux_lo(aux->imm_u64));
                const uint32_t operands[3] = { inst->op0, inst->op1, inst->op2 };
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_cstr(ob, what < WF_VEC_COUNT ? wf_ir_vec_names[what] : "badinsn");
                for (uint32_t k = 0u; k < wf_ir_op_operand_count_tbl[inst->op]; k += 1u)
                {
                    wf_ir_out_cstr(ob, k == 0u ? " " : ", ");
                    wf_ir_out_val(ob, operands[k]);
                }
                wf_ir_out_cstr(ob, " imm ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_vec_imm(wf_ir_aux_lo(aux->imm_u64)));
                break;
            }
            case WF_IR_OP_VEXTRACT_LANE:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, " lane ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                wf_ir_out_cstr(ob, " elem ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_hi(aux->imm_u64));
                break;
            case WF_IR_OP_VINSERT_LANE:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_val(ob, inst->op1);
                wf_ir_out_cstr(ob, " lane ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_lo(aux->imm_u64));
                wf_ir_out_cstr(ob, " elem ");
                wf_ir_out_u64(ob, (uint64_t)wf_ir_aux_hi(aux->imm_u64));
                break;
            case WF_IR_OP_CALL:
            case WF_IR_OP_SYSCALL:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                wf_ir_out_str(ob, " ", 1u);
                if (inst->op == WF_IR_OP_CALL)
                {
                    wf_ir_out_sym(ob, mod, aux->alias_id);
                }
                wf_ir_out_str(ob, "(", 1u);
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    if (k != 0u)
                    {
                        wf_ir_out_cstr(ob, ", ");
                    }
                    wf_ir_out_val(ob, off + k < fn->call_arg_count ? fn->call_args[off + k] : BUSTER_WF_IR_VAL_NONE);
                }
                wf_ir_out_str(ob, ")", 1u);
                wf_ir_out_call_abi(ob, fn, inst, aux);
                break;
            }
            case WF_IR_OP_CALL_IND:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_str(ob, "(", 1u);
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    if (k != 0u)
                    {
                        wf_ir_out_cstr(ob, ", ");
                    }
                    wf_ir_out_val(ob, off + k < fn->call_arg_count ? fn->call_args[off + k] : BUSTER_WF_IR_VAL_NONE);
                }
                wf_ir_out_str(ob, ")", 1u);
                if (aux->alias_id != 0u)
                {
                    wf_ir_out_cstr(ob, " sig ");
                    wf_ir_out_u64(ob, (uint64_t)aux->alias_id);
                }
                wf_ir_out_call_abi(ob, fn, inst, aux);
                break;
            }
            case WF_IR_OP_BR:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_bb_edge(ob, wf_ir_aux_lo(aux->imm_u64), wf_ir_aux_hi(aux->imm_u64));
                break;
            case WF_IR_OP_COND_BR:
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_bb_edge(ob, inst->op1, wf_ir_aux_lo(aux->imm_u64));
                wf_ir_out_cstr(ob, ", ");
                wf_ir_out_bb_edge(ob, inst->op2, wf_ir_aux_hi(aux->imm_u64));
                break;
            case WF_IR_OP_BR_TABLE:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, ", default ");
                wf_ir_out_bb_edge(ob, inst->op1, inst->op2);
                wf_ir_out_cstr(ob, " [");
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    if (k != 0u)
                    {
                        wf_ir_out_cstr(ob, ", ");
                    }
                    if (off + k < fn->switch_case_count)
                    {
                        const WfOptSwitchCase* const sc = &fn->switch_cases[off + k];
                        wf_ir_out_i64(ob, sc->value);
                        wf_ir_out_cstr(ob, " => ");
                        wf_ir_out_bb_edge(ob, sc->target_bb, sc->edge_ord);
                    }
                }
                wf_ir_out_str(ob, "]", 1u);
                break;
            }
            case WF_IR_OP_INDIRECT_BR:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                wf_ir_out_str(ob, " ", 1u);
                wf_ir_out_val(ob, inst->op0);
                wf_ir_out_cstr(ob, " [");
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    if (k != 0u)
                    {
                        wf_ir_out_cstr(ob, ", ");
                    }
                    if (off + k < fn->ind_target_count)
                    {
                        wf_ir_out_bb_edge(ob, fn->ind_targets[off + k].target_bb, fn->ind_targets[off + k].edge_ord);
                    }
                }
                wf_ir_out_str(ob, "]", 1u);
                break;
            }
            case WF_IR_OP_RET:
                if (inst->op0 != BUSTER_WF_IR_VAL_NONE)
                {
                    wf_ir_out_str(ob, " ", 1u);
                    wf_ir_out_val(ob, inst->op0);
                }
                wf_ir_out_cstr(ob, (aux->meta & BUSTER_WF_IR_RET_SIGNED) != 0u ? " signed" : "");
                wf_ir_out_abi(ob, aux->meta);
                break;
            default:
                break;
        }
    }
    wf_ir_out_str(ob, "\n", 1u);
}

// The names of a function's features: a level's, when it has just those. Baseline x86-64's have none.
typedef struct WfIrIsaLevel WfIrIsaLevel;
struct WfIrIsaLevel
{
    const char* name;
    uint64_t isa;
};

static const WfIrIsaLevel wf_ir_isa_levels[4] = {
    { "x86-64-v2", BUSTER_WF_ISA_MASK_V2 },
    { "x86-64-v3", BUSTER_WF_ISA_MASK_V3 },
    { "x86-64-v4", BUSTER_WF_ISA_MASK_V4 },
    { "znver5", BUSTER_WF_ISA_MASK_ZNVER5 },
};

static void wf_ir_out_isa(WfIrOutBuf* ob, uint64_t isa)
{
    const char* name = NULL;
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        name = isa == wf_ir_isa_levels[k].isa ? wf_ir_isa_levels[k].name : name;
    }
    wf_ir_out_cstr(ob, name != NULL ? name : "isa=");
    if (name == NULL)
    {
        wf_ir_out_hex64(ob, isa);
    }
}

static void wf_ir_print_one_func(WfIrOutBuf* ob, const WfOptModule* mod, uint32_t fi)
{
    const WfOptFunc* const fn = &mod->funcs[fi];
    wf_ir_out_cstr(ob, "\nfn ");
    wf_ir_out_sym(ob, mod, fn->sym_id);
    wf_ir_out_str(ob, "(", 1u);
    for (uint32_t p = 0u; p < fn->param_count; p += 1u)
    {
        if (p != 0u)
        {
            wf_ir_out_cstr(ob, ", ");
        }
        const uint8_t pt = mod->param_tys[fn->param_off + p];
        wf_ir_out_cstr(ob, pt < WF_IR_TY_COUNT ? wf_ir_type_names[pt] : "badty");
        if (pt == WF_IR_TY_AGG)
        {
            wf_ir_out_str(ob, " ", 1u);
            wf_ir_out_u64(ob, (uint64_t)mod->param_agg_sizes[fn->param_off + p]);
        }
    }
    if ((fn->flags & BUSTER_WF_IR_FN_VARIADIC) != 0u)
    {
        if (fn->param_count != 0u)
        {
            wf_ir_out_cstr(ob, ", ");
        }
        wf_ir_out_cstr(ob, "...");
    }
    wf_ir_out_cstr(ob, ") -> ");
    wf_ir_out_cstr(ob, fn->ret_ty < WF_IR_TY_COUNT ? wf_ir_type_names[fn->ret_ty] : "badty");
    if (fn->ret_ty == WF_IR_TY_AGG)
    {
        wf_ir_out_str(ob, " ", 1u);
        wf_ir_out_u64(ob, (uint64_t)fn->ret_agg_size);
        wf_ir_out_cstr(ob, (fn->flags & BUSTER_WF_IR_FN_RETURNS_IN_MEMORY) != 0u ? " in_memory" : "");
    }
    wf_ir_out_cstr(ob, " [");
    bool need_comma = false;
    if ((fn->flags & BUSTER_WF_IR_FN_FENV) != 0u)
    {
        wf_ir_out_cstr(ob, "fenv, ");
    }
    if ((fn->flags & BUSTER_WF_IR_FN_STATIC) != 0u)
    {
        wf_ir_out_cstr(ob, "static");
        need_comma = true;
    }
    if ((fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u)
    {
        if (need_comma)
        {
            wf_ir_out_cstr(ob, ", ");
        }
        wf_ir_out_cstr(ob, "acyclic");
        need_comma = true;
    }
    if ((fn->flags & BUSTER_WF_IR_FN_LEAF) != 0u)
    {
        if (need_comma)
        {
            wf_ir_out_cstr(ob, ", ");
        }
        wf_ir_out_cstr(ob, "leaf");
        need_comma = true;
    }
    if ((fn->flags & BUSTER_WF_IR_FN_HAS_IRREDUCIBLE) != 0u)
    {
        if (need_comma)
        {
            wf_ir_out_cstr(ob, ", ");
        }
        wf_ir_out_cstr(ob, "irreducible");
        need_comma = true;
    }
    if (fn->isa != BUSTER_WF_ISA_MASK_X86_64)
    {
        if (need_comma)
        {
            wf_ir_out_cstr(ob, ", ");
        }
        wf_ir_out_isa(ob, fn->isa);
        need_comma = true;
    }
    if (need_comma)
    {
        wf_ir_out_cstr(ob, ", ");
    }
    wf_ir_out_cstr(ob, "loop_count=");
    wf_ir_out_u64(ob, (uint64_t)fn->loop_count);
    wf_ir_out_cstr(ob, "] {\n");

    ob->fn_inst_count = fn->inst_count;
    ob->fn_home_count = fn->home_count;
    if (fn->home_count != 0u)
    {
        wf_ir_out_cstr(ob, "homes [");
        for (uint32_t h = 0u; h < fn->home_count; h += 1u)
        {
            if (h != 0u)
            {
                wf_ir_out_cstr(ob, ", ");
            }
            const uint8_t ht = fn->home_tys[h];
            wf_ir_out_cstr(ob, ht < WF_IR_TY_COUNT ? wf_ir_type_names[ht] : "badty");
        }
        wf_ir_out_cstr(ob, "]\n");
    }

    for (uint32_t bb = 0u; bb < fn->block_count; bb += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[bb];
        wf_ir_out_cstr(ob, "bb");
        wf_ir_out_u64(ob, (uint64_t)bb);
        if ((blk->flags & BUSTER_WF_BB_ADDR_TAKEN) != 0u)
        {
            wf_ir_out_cstr(ob, " [addr_taken]");
        }
        wf_ir_out_cstr(ob, ":\n");
        const uint32_t body_n = blk->inst_count > 0u ? blk->inst_count - 1u : 0u;
        for (uint32_t k = 0u; k < body_n; k += 1u)
        {
            wf_ir_print_inst(ob, mod, fn, blk->inst_off + k);
        }
        for (uint32_t w = 0u; w < blk->hw_count; w += 1u)
        {
            const WfOptHomeWrite hw = fn->home_writes[blk->hw_off + w];
            wf_ir_out_cstr(ob, "  home_write %h");
            wf_ir_out_u64(ob, (uint64_t)hw.home);
            wf_ir_out_cstr(ob, " = ");
            wf_ir_out_val(ob, hw.val);
            wf_ir_out_str(ob, "\n", 1u);
        }
        if (blk->inst_count > 0u)
        {
            wf_ir_print_inst(ob, mod, fn, blk->inst_off + body_n);
        }
    }
    ob->fn_inst_count = 0u;
    ob->fn_home_count = 0u;
    wf_ir_out_cstr(ob, "}\n");
}

static bool wf_opt_print_func_ir(const WfOptModule* mod, uint32_t fi, char* out_buf, size_t out_cap, size_t* out_len)
{
    WfIrOutBuf ob;
    ob.data = out_buf;
    ob.used = 0u;
    ob.cap = out_cap;
    ob.fn_inst_count = 0u;
    ob.fn_home_count = 0u;
    ob.overflow = (out_buf == NULL || out_cap == 0u || fi >= mod->func_count);
    if (!ob.overflow)
    {
        ob.data[0] = '\0';
        wf_ir_print_one_func(&ob, mod, fi);
    }
    if (out_len != NULL)
    {
        *out_len = ob.used;
    }
    return !ob.overflow;
}

static bool wf_opt_print_ir(const WfOptModule* mod, char* out_buf, size_t out_cap, size_t* out_len)
{
    WfIrOutBuf ob;
    ob.data = out_buf;
    ob.used = 0u;
    ob.cap = out_cap;
    ob.fn_inst_count = 0u;
    ob.fn_home_count = 0u;
    ob.overflow = (out_buf == NULL || out_cap == 0u || mod->globals_in_object);
    if (!ob.overflow)
    {
        ob.data[0] = '\0';
    }
    wf_ir_out_cstr(&ob, "; wf_opt_ir v1\n");

    // 1. Extern functions and globals
    for (uint32_t si = 0u; si < mod->sym_count && !ob.overflow; si += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[si];
        if (s->kind == WF_IR_SYM_FUNC_EXTERN)
        {
            wf_ir_out_cstr(&ob, "extern fn ");
            wf_ir_out_sym(&ob, mod, si);
            wf_ir_out_str(&ob, "(", 1u);
            for (uint32_t p = 0u; p < s->param_count; p += 1u)
            {
                if (p != 0u)
                {
                    wf_ir_out_cstr(&ob, ", ");
                }
                const uint8_t pt = mod->param_tys[s->param_off + p];
                wf_ir_out_cstr(&ob, pt < WF_IR_TY_COUNT ? wf_ir_type_names[pt] : "badty");
                if (pt == WF_IR_TY_AGG)
                {
                    wf_ir_out_str(&ob, " ", 1u);
                    wf_ir_out_u64(&ob, (uint64_t)mod->param_agg_sizes[s->param_off + p]);
                }
            }
            if (s->is_variadic != 0u)
            {
                if (s->param_count != 0u)
                {
                    wf_ir_out_cstr(&ob, ", ");
                }
                wf_ir_out_cstr(&ob, "...");
            }
            wf_ir_out_cstr(&ob, ") -> ");
            wf_ir_out_cstr(&ob, s->ret_ty < WF_IR_TY_COUNT ? wf_ir_type_names[s->ret_ty] : "badty");
            wf_ir_out_str(&ob, "\n", 1u);
        }
        else if (s->kind == WF_IR_SYM_GLOBAL_EXTERN)
        {
            wf_ir_out_cstr(&ob, "extern global ");
            wf_ir_out_sym(&ob, mod, si);
            wf_ir_out_cstr(&ob, (s->flags & BUSTER_WF_IR_SYM_TLS) != 0u ? " tls" : "");
            wf_ir_out_str(&ob, "\n", 1u);
        }
        else if (s->kind == WF_IR_SYM_GLOBAL_DATA || s->kind == WF_IR_SYM_GLOBAL_RODATA || s->kind == WF_IR_SYM_GLOBAL_BSS)
        {
            wf_ir_out_cstr(&ob, "global ");
            wf_ir_out_sym(&ob, mod, si);
            if (s->kind == WF_IR_SYM_GLOBAL_DATA)
            {
                wf_ir_out_cstr(&ob, " data");
            }
            else if (s->kind == WF_IR_SYM_GLOBAL_RODATA)
            {
                wf_ir_out_cstr(&ob, " rodata");
            }
            else
            {
                wf_ir_out_cstr(&ob, " bss");
            }
            wf_ir_out_cstr(&ob, " align ");
            wf_ir_out_u64(&ob, (uint64_t)s->align);
            wf_ir_out_cstr(&ob, " size ");
            wf_ir_out_u64(&ob, (uint64_t)s->data_size);
            if ((s->flags & BUSTER_WF_IR_SYM_PAGE_END_GUARD) != 0u)
            {
                wf_ir_out_cstr(&ob, " page_end");
            }
            if ((s->flags & BUSTER_WF_IR_SYM_STATIC) != 0u)
            {
                wf_ir_out_cstr(&ob, " static");
            }
            wf_ir_out_cstr(&ob, (s->flags & BUSTER_WF_IR_SYM_TLS) != 0u ? " tls" : "");
            if (s->data_off != UINT32_MAX && s->data_size != 0u && s->data_off + s->data_size <= mod->data_used)
            {
                wf_ir_out_cstr(&ob, " = hex \"");
                for (uint32_t b = 0u; b < s->data_size; b += 1u)
                {
                    wf_ir_out_hex_byte(&ob, mod->data_pool[s->data_off + b]);
                }
                wf_ir_out_str(&ob, "\"", 1u);
            }
            for (uint32_t r = 0u; r < s->reloc_count; r += 1u)
            {
                const WfOptGlobalReloc* const gr = &mod->relocs[s->reloc_off + r];
                wf_ir_out_cstr(&ob, " reloc ");
                wf_ir_out_u64(&ob, (uint64_t)gr->byte_off);
                wf_ir_out_str(&ob, ":", 1u);
                if (gr->target_sym == BUSTER_WF_IR_SYM_NONE)
                {
                    wf_ir_out_cstr(&ob, "blockaddr ");
                    wf_ir_out_sym(&ob, mod, wf_ir_aux_lo((uint64_t)gr->addend));
                    wf_ir_out_cstr(&ob, " bb");
                    wf_ir_out_u64(&ob, wf_ir_aux_hi((uint64_t)gr->addend));
                }
                else
                {
                    wf_ir_out_sym(&ob, mod, gr->target_sym);
                    if (gr->addend >= 0)
                    {
                        wf_ir_out_str(&ob, "+", 1u);
                    }
                    wf_ir_out_i64(&ob, gr->addend);
                }
            }
            wf_ir_out_str(&ob, "\n", 1u);
        }
    }

    // 2. Function definitions
    for (uint32_t fi = 0u; fi < mod->func_count && !ob.overflow; fi += 1u)
    {
        wf_ir_print_one_func(&ob, mod, fi);
    }

    if (out_len != NULL)
    {
        *out_len = ob.used;
    }
    return !ob.overflow;
}

// ---------------------------------------------------------------------------
// 2. Deterministic Canonical Textual IR Parser (wf_opt_parse_ir)
// ---------------------------------------------------------------------------

typedef struct WfIrLex WfIrLex;
struct WfIrLex
{
    const char* s;
    size_t len;
    size_t pos;
    uint32_t line;
    char* err;
    size_t err_cap;
    bool failed;
    uint32_t* names;     // the module's symbols by the hash of their names, each number plus 1, with 0 for a free place
    uint32_t name_mask;  // how many places there are, a power of two, less 1
    uint32_t* values;    // a function's rows by the numbers of their values in the text, all BUSTER_WF_IR_VAL_NONE between two functions
};

#define BUSTER_WF_IR_TEXT_ROWS 65536u // the most rows of a function, and one more than the highest number of a value

static void wf_ir_lex_err(WfIrLex* lx, const char* msg)
{
    if (!lx->failed)
    {
        lx->failed = true;
        if (lx->err != NULL && lx->err_cap != 0u)
        {
            (void)snprintf(lx->err, lx->err_cap, "line %u: %s", lx->line, msg);
        }
    }
}

static bool wf_ir_is_ident_ch(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '.' || c == '$';
}

static void wf_ir_skip_ws(WfIrLex* lx)
{
    bool progress = true;
    while (progress && lx->pos < lx->len)
    {
        const char c = lx->s[lx->pos];
        if (c == '\n')
        {
            lx->line += 1u;
            lx->pos += 1u;
        }
        else if (c == ' ' || c == '\t' || c == '\r')
        {
            lx->pos += 1u;
        }
        else if (c == ';')
        {
            while (lx->pos < lx->len && lx->s[lx->pos] != '\n')
            {
                lx->pos += 1u;
            }
        }
        else
        {
            progress = false;
        }
    }
}

static void wf_ir_skip_hws(WfIrLex* lx)
{
    while (lx->pos < lx->len && (lx->s[lx->pos] == ' ' || lx->s[lx->pos] == '\t' || lx->s[lx->pos] == '\r'))
    {
        lx->pos += 1u;
    }
}

static bool wf_ir_peek_ch(WfIrLex* lx, char c)
{
    wf_ir_skip_ws(lx);
    return lx->pos < lx->len && lx->s[lx->pos] == c;
}

static bool wf_ir_consume_ch(WfIrLex* lx, char c)
{
    bool ok = false;
    wf_ir_skip_ws(lx);
    if (lx->pos < lx->len && lx->s[lx->pos] == c)
    {
        lx->pos += 1u;
        ok = true;
    }
    return ok;
}

static bool wf_ir_read_word(WfIrLex* lx, const char** out_p, uint32_t* out_len)
{
    bool ok = false;
    wf_ir_skip_ws(lx);
    const size_t start = lx->pos;
    while (lx->pos < lx->len && wf_ir_is_ident_ch(lx->s[lx->pos]))
    {
        lx->pos += 1u;
    }
    if (lx->pos > start)
    {
        *out_p = lx->s + start;
        *out_len = (uint32_t)(lx->pos - start);
        ok = true;
    }
    return ok;
}

static bool wf_ir_word_eq(const char* p, uint32_t len, const char* lit)
{
    const size_t ll = strlen(lit);
    return len == ll && memcmp(p, lit, ll) == 0;
}

static bool wf_ir_consume_kw(WfIrLex* lx, const char* kw)
{
    bool ok = false;
    wf_ir_skip_ws(lx);
    const size_t saved = lx->pos;
    const char* p = NULL;
    uint32_t n = 0u;
    if (wf_ir_read_word(lx, &p, &n) && wf_ir_word_eq(p, n, kw))
    {
        ok = true;
    }
    else
    {
        lx->pos = saved;
    }
    return ok;
}

static bool wf_ir_read_u64(WfIrLex* lx, uint64_t* out);

// A function's features, by a level's name, whose dashes no word has, or as isa=0x...
static bool wf_ir_consume_isa(WfIrLex* lx, uint64_t* isa)
{
    bool ok = false;
    wf_ir_skip_ws(lx);
    for (uint32_t k = 0u; k < 4u && !ok; k += 1u)
    {
        const char* const name = wf_ir_isa_levels[k].name;
        const size_t n = strlen(name);
        ok = lx->len - lx->pos > n && memcmp(lx->s + lx->pos, name, n) == 0 && !wf_ir_is_ident_ch(lx->s[lx->pos + n]);
        lx->pos += ok ? n : 0u;
        *isa = ok ? wf_ir_isa_levels[k].isa : *isa;
    }
    if (!ok && wf_ir_consume_kw(lx, "isa"))
    {
        ok = wf_ir_consume_ch(lx, '=') && wf_ir_read_u64(lx, isa);
    }
    return ok;
}

static bool wf_ir_read_u64(WfIrLex* lx, uint64_t* out)
{
    bool ok = false;
    wf_ir_skip_ws(lx);
    if (lx->pos < lx->len)
    {
        uint64_t val = 0u;
        if (lx->pos + 2u <= lx->len && lx->s[lx->pos] == '0' &&
            (lx->s[lx->pos + 1u] == 'x' || lx->s[lx->pos + 1u] == 'X'))
        {
            lx->pos += 2u;
            uint32_t digs = 0u;
            while (lx->pos < lx->len)
            {
                const char c = lx->s[lx->pos];
                uint64_t d = 16u;
                if (c >= '0' && c <= '9')
                {
                    d = (uint64_t)(c - '0');
                }
                else if (c >= 'a' && c <= 'f')
                {
                    d = (uint64_t)(10 + (c - 'a'));
                }
                else if (c >= 'A' && c <= 'F')
                {
                    d = (uint64_t)(10 + (c - 'A'));
                }
                if (d >= 16u)
                {
                    break;
                }
                val = (val << 4) | d;
                lx->pos += 1u;
                digs += 1u;
            }
            ok = (digs != 0u);
        }
        else
        {
            uint32_t digs = 0u;
            while (lx->pos < lx->len && lx->s[lx->pos] >= '0' && lx->s[lx->pos] <= '9')
            {
                val = val * 10u + (uint64_t)(lx->s[lx->pos] - '0');
                lx->pos += 1u;
                digs += 1u;
            }
            ok = (digs != 0u);
        }
        if (ok)
        {
            *out = val;
        }
    }
    return ok;
}

static bool wf_ir_read_i64(WfIrLex* lx, int64_t* out)
{
    bool ok = false;
    wf_ir_skip_ws(lx);
    bool neg = false;
    if (lx->pos < lx->len && (lx->s[lx->pos] == '-' || lx->s[lx->pos] == '+'))
    {
        neg = (lx->s[lx->pos] == '-');
        lx->pos += 1u;
    }
    uint64_t mag = 0u;
    if (wf_ir_read_u64(lx, &mag))
    {
        *out = neg ? (int64_t)(0u - mag) : (int64_t)mag;
        ok = true;
    }
    return ok;
}

static uint8_t wf_ir_parse_type_word(const char* p, uint32_t len)
{
    uint8_t out = WF_IR_TY_COUNT;
    for (uint8_t t = 0u; t < WF_IR_TY_COUNT; t += 1u)
    {
        if (wf_ir_word_eq(p, len, wf_ir_type_names[t]))
        {
            out = t;
            break;
        }
    }
    return out;
}

#define BUSTER_WF_IR_TEXT_HOME_TAG UINT32_C(0x40000000)

static uint32_t wf_ir_parse_val_id(WfIrLex* lx)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    uint64_t v = 0u;
    if (wf_ir_consume_ch(lx, '%'))
    {
        const bool is_home = lx->pos < lx->len && lx->s[lx->pos] == 'h';
        if (is_home)
        {
            lx->pos += 1u;
        }
        if (wf_ir_read_u64(lx, &v) && v < BUSTER_WF_IR_TEXT_HOME_TAG)
        {
            id = is_home ? (BUSTER_WF_IR_TEXT_HOME_TAG | (uint32_t)v) : (uint32_t)v;
        }
        else
        {
            wf_ir_lex_err(lx, "expected %value or %hN");
        }
    }
    else
    {
        wf_ir_lex_err(lx, "expected %value");
    }
    return id;
}

static bool wf_ir_parse_bb_edge(WfIrLex* lx, uint32_t* out_bb, uint32_t* out_ord, bool* saw_explicit_ord)
{
    bool ok = false;
    wf_ir_skip_ws(lx);
    if (lx->pos + 2u < lx->len && lx->s[lx->pos] == 'b' && lx->s[lx->pos + 1u] == 'b')
    {
        lx->pos += 2u;
        uint64_t b = 0u;
        if (wf_ir_read_u64(lx, &b))
        {
            *out_bb = (uint32_t)b;
            *out_ord = UINT32_MAX;
            if (lx->pos < lx->len && lx->s[lx->pos] == '#')
            {
                lx->pos += 1u;
                uint64_t o = 0u;
                if (wf_ir_read_u64(lx, &o))
                {
                    *out_ord = (uint32_t)o;
                    if (saw_explicit_ord != NULL)
                    {
                        *saw_explicit_ord = true;
                    }
                    ok = true;
                }
            }
            else
            {
                ok = true;
            }
        }
    }
    if (!ok)
    {
        wf_ir_lex_err(lx, "expected bbN[#ord]");
    }
    return ok;
}

// The place of the name P of N bytes in LX's table: where its symbol is, or a free one. Only this makes symbols while a text is read, and the
// table has more places than the module.
static uint32_t* wf_ir_name_place(const WfIrLex* lx, const WfOptModule* mod, const char* p, uint32_t n)
{
    uint64_t hash = UINT64_C(0xCBF29CE484222325);
    for (uint32_t k = 0u; k < n; k += 1u)
    {
        hash = (hash ^ (uint8_t)p[k]) * UINT64_C(0x100000001B3);
    }
    uint32_t at = (uint32_t)(hash ^ (hash >> 32)) & lx->name_mask; // the last letters are in the low bits alone
    bool found = false;
    while (lx->names[at] != 0u && !found)
    {
        const WfOptSymbol* const s = &mod->syms[lx->names[at] - 1u];
        found = s->name_len == n && memcmp(mod->str_pool + s->name_off, p, n) == 0;
        at = found ? at : (at + 1u) & lx->name_mask;
    }
    return &lx->names[at];
}

static uint32_t wf_ir_parse_sym_ref(WfIrLex* lx, WfOptModule* mod)
{
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    wf_ir_skip_ws(lx);
    if (lx->pos < lx->len && lx->s[lx->pos] == '@')
    {
        lx->pos += 1u;
        const char* p = NULL;
        uint32_t n = 0u;
        if (wf_ir_read_word(lx, &p, &n))
        {
            uint32_t* const place = n < 128u ? wf_ir_name_place(lx, mod, p, n) : NULL;
            if (place != NULL && *place == 0u)
            {
                sym_id = wf_opt_mod_add_sym_unique(mod, p, n, WF_IR_SYM_FUNC_EXTERN, WF_IR_TY_VOID);
                *place = sym_id != BUSTER_WF_IR_SYM_NONE ? sym_id + 1u : 0u;
            }
            else if (place != NULL)
            {
                sym_id = *place - 1u;
            }
        }
    }
    if (sym_id == BUSTER_WF_IR_SYM_NONE)
    {
        wf_ir_lex_err(lx, "expected @symbol");
    }
    return sym_id;
}

static bool wf_ir_parse_op_and_flags(const char* word, uint32_t len, uint8_t* out_op, uint16_t* out_flags)
{
    bool ok = false;
    *out_op = WF_IR_OP_INVALID;
    *out_flags = 0u;

    // Longest-prefix match against wf_ir_op_names[] (handles dotted opcodes like atomic.load, call.ind, load.aligned_page!).
    uint32_t best_len = 0u;
    uint8_t best_op = WF_IR_OP_INVALID;
    for (uint8_t op = 1u; op < WF_IR_OP_COUNT; op += 1u)
    {
        const char* const name = wf_ir_op_names[op];
        const uint32_t nlen = (uint32_t)strlen(name);
        if (nlen <= len && nlen > best_len && memcmp(word, name, nlen) == 0 &&
            (nlen == len || word[nlen] == '.'))
        {
            best_len = nlen;
            best_op = op;
        }
    }
    if (best_op != WF_IR_OP_INVALID)
    {
        *out_op = best_op;
        ok = true;
        uint32_t at = best_len;
        while (at < len && ok)
        {
            if (word[at] != '.')
            {
                ok = false;
                break;
            }
            at += 1u;
            const uint32_t fs = at;
            while (at < len && word[at] != '.')
            {
                at += 1u;
            }
            const uint32_t fl = at - fs;
            const char* const fp = word + fs;
            if (wf_ir_word_eq(fp, fl, "nsw"))
            {
                *out_flags |= BUSTER_WF_IR_F_NSW;
            }
            else if (wf_ir_word_eq(fp, fl, "nuw"))
            {
                *out_flags |= BUSTER_WF_IR_F_NUW;
            }
            else if (wf_ir_word_eq(fp, fl, "wrap"))
            {
                *out_flags |= BUSTER_WF_IR_F_WRAP;
            }
            else if (wf_ir_word_eq(fp, fl, "exact"))
            {
                *out_flags |= BUSTER_WF_IR_F_EXACT;
            }
            else if (wf_ir_word_eq(fp, fl, "volatile"))
            {
                *out_flags |= BUSTER_WF_IR_F_VOLATILE;
            }
            else if (wf_ir_word_eq(fp, fl, "relaxed"))
            {
                *out_flags |= wf_ir_pack_mo(WF_IR_MO_RELAXED);
            }
            else if (wf_ir_word_eq(fp, fl, "consume"))
            {
                *out_flags |= wf_ir_pack_mo(WF_IR_MO_CONSUME);
            }
            else if (wf_ir_word_eq(fp, fl, "acquire"))
            {
                *out_flags |= wf_ir_pack_mo(WF_IR_MO_ACQUIRE);
            }
            else if (wf_ir_word_eq(fp, fl, "release"))
            {
                *out_flags |= wf_ir_pack_mo(WF_IR_MO_RELEASE);
            }
            else if (wf_ir_word_eq(fp, fl, "acq_rel"))
            {
                *out_flags |= wf_ir_pack_mo(WF_IR_MO_ACQ_REL);
            }
            else if (wf_ir_word_eq(fp, fl, "seq_cst"))
            {
                *out_flags |= wf_ir_pack_mo(WF_IR_MO_SEQ_CST);
            }
            else if (wf_ir_word_eq(fp, fl, "fp_off"))
            {
                *out_flags |= BUSTER_WF_IR_F_FP_CONTRACT_OFF;
            }
            else if (wf_ir_word_eq(fp, fl, "fp_fast_contract"))
            {
                *out_flags |= BUSTER_WF_IR_F_FP_CONTRACT_FAST;
            }
            else if (wf_ir_word_eq(fp, fl, "fast"))
            {
                *out_flags |= BUSTER_WF_IR_F_FP_FAST;
            }
            else if (wf_ir_word_eq(fp, fl, "fenv"))
            {
                *out_flags |= BUSTER_WF_IR_F_FP_FENV;
            }
            else if (wf_ir_word_eq(fp, fl, "range"))
            {
                *out_flags |= BUSTER_WF_IR_F_RANGE_PROVED;
            }
            else if (wf_ir_word_eq(fp, fl, "weak"))
            {
                *out_flags |= BUSTER_WF_IR_F_ATOMIC_WEAK;
            }
            else if (wf_ir_word_eq(fp, fl, "static_extent"))
            {
                *out_flags |= BUSTER_WF_IR_F_STATIC_EXTENT;
            }
            else if (wf_ir_word_eq(fp, fl, "helper"))
            {
                *out_flags |= BUSTER_WF_IR_F_IMPLICIT_HELPER;
            }
            else
            {
                ok = false;
            }
        }
    }
    return ok;
}

static bool wf_ir_parse_hex_nibble(char c, uint8_t* out)
{
    bool ok = true;
    if (c >= '0' && c <= '9')
    {
        *out = (uint8_t)(c - '0');
    }
    else if (c >= 'a' && c <= 'f')
    {
        *out = (uint8_t)(10 + (c - 'a'));
    }
    else if (c >= 'A' && c <= 'F')
    {
        *out = (uint8_t)(10 + (c - 'A'));
    }
    else
    {
        ok = false;
    }
    return ok;
}

static bool wf_ir_parse_sig_params(WfIrLex* lx, WfOptModule* mod, uint32_t* out_off, uint32_t* out_cnt, bool* out_var)
{
    bool ok = false;
    *out_off = mod->param_used;
    *out_cnt = 0u;
    *out_var = false;
    if (wf_ir_consume_ch(lx, '('))
    {
        ok = true;
        if (!wf_ir_peek_ch(lx, ')'))
        {
            while (ok)
            {
                wf_ir_skip_ws(lx);
                if (lx->pos + 3u <= lx->len && memcmp(lx->s + lx->pos, "...", 3u) == 0)
                {
                    lx->pos += 3u;
                    *out_var = true;
                    break;
                }
                const char* tw = NULL;
                uint32_t tlen = 0u;
                if (!wf_ir_read_word(lx, &tw, &tlen))
                {
                    wf_ir_lex_err(lx, "expected parameter type");
                    ok = false;
                    break;
                }
                const uint8_t ty = wf_ir_parse_type_word(tw, tlen);
                if (ty >= WF_IR_TY_COUNT || mod->param_used >= mod->param_cap)
                {
                    wf_ir_lex_err(lx, "invalid parameter type or param overflow");
                    ok = false;
                    break;
                }
                uint32_t agg_sz = 0u;
                if (ty == WF_IR_TY_AGG)
                {
                    uint64_t sz = 0u;
                    if (!wf_ir_read_u64(lx, &sz))
                    {
                        wf_ir_lex_err(lx, "expected agg param size");
                        ok = false;
                        break;
                    }
                    agg_sz = (uint32_t)sz;
                }
                mod->param_tys[mod->param_used] = ty;
                mod->param_agg_sizes[mod->param_used] = agg_sz;
                mod->param_used += 1u;
                *out_cnt += 1u;
                if (!wf_ir_consume_ch(lx, ','))
                {
                    break;
                }
            }
        }
        if (ok && !wf_ir_consume_ch(lx, ')'))
        {
            wf_ir_lex_err(lx, "expected ')' after parameter list");
            ok = false;
        }
    }
    return ok;
}

static bool wf_ir_parse_call_arglist(WfIrLex* lx, WfOptFunc* fn, uint32_t* out_off, uint32_t* out_cnt)
{
    bool ok = false;
    *out_off = fn->call_arg_count;
    *out_cnt = 0u;
    if (wf_ir_consume_ch(lx, '('))
    {
        ok = true;
        if (!wf_ir_peek_ch(lx, ')'))
        {
            while (ok)
            {
                const uint32_t v = wf_ir_parse_val_id(lx);
                if (lx->failed || fn->call_arg_count >= fn->call_arg_cap)
                {
                    ok = false;
                    break;
                }
                fn->call_args[fn->call_arg_count++] = v;
                *out_cnt += 1u;
                if (!wf_ir_consume_ch(lx, ','))
                {
                    break;
                }
            }
        }
        if (ok && !wf_ir_consume_ch(lx, ')'))
        {
            wf_ir_lex_err(lx, "expected ')' after call args");
            ok = false;
        }
    }
    return ok;
}

// The number of the value that the text calls RAW_ID. A home that isn't there gets the first number past all values, and so does
// a %N that no row has if it is a home's number in memory: the verifier refuses both.
static uint32_t wf_ir_remap_parsed_val(const uint32_t* map, uint32_t map_cap, uint32_t inst_count,
                                       uint32_t home_count, uint32_t raw_id)
{
    const uint32_t values = inst_count + home_count;
    uint32_t out = raw_id;
    if (raw_id != BUSTER_WF_IR_VAL_NONE)
    {
        if ((raw_id & BUSTER_WF_IR_TEXT_HOME_TAG) != 0u)
        {
            const uint32_t h = raw_id & ~BUSTER_WF_IR_TEXT_HOME_TAG;
            out = h < home_count ? (inst_count + h) : values;
        }
        else if (raw_id < map_cap && map[raw_id] != BUSTER_WF_IR_VAL_NONE)
        {
            out = map[raw_id];
        }
        else if (raw_id >= inst_count && raw_id < values)
        {
            out = values;
        }
    }
    return out;
}

static uint32_t wf_ir_parse_piece(WfIrLex* lx)
{
    uint64_t piece = 0u;
    if (wf_ir_consume_kw(lx, "piece") && (!wf_ir_read_u64(lx, &piece) || piece > UINT32_MAX))
    {
        wf_ir_lex_err(lx, "expected a number of bytes after 'piece'");
    }
    return (uint32_t)piece;
}

static uint32_t wf_ir_parse_abi(WfIrLex* lx)
{
    uint64_t cls = 0u;
    if (wf_ir_consume_kw(lx, "abi") && !wf_ir_read_u64(lx, &cls))
    {
        wf_ir_lex_err(lx, "expected a class after 'abi'");
    }
    return (uint32_t)cls << BUSTER_WF_IR_ABI_SHIFT;
}

static bool wf_ir_parse_call_abi(WfIrLex* lx, WfOptFunc* fn, WfOptInstAux* aux)
{
    uint64_t signs = 0u;
    bool ok = true;
    aux->meta = wf_ir_consume_kw(lx, "variadic") ? BUSTER_WF_IR_CALL_MAYBE_VARIADIC : 0u;
    if (wf_ir_consume_kw(lx, "pure"))
    {
        aux->meta |= BUSTER_WF_IR_CALL_KNOWN_PURE;
    }
    if (wf_ir_consume_kw(lx, "signed"))
    {
        ok = wf_ir_read_u64(lx, &signs) && signs <= BUSTER_WF_IR_CALL_SIGNED_MASK;
        aux->meta |= (uint32_t)(signs & BUSTER_WF_IR_CALL_SIGNED_MASK) << BUSTER_WF_IR_CALL_SIGNED_SHIFT;
    }
    if (ok && wf_ir_consume_kw(lx, "abi"))
    {
        aux->meta |= (fn->const_pool_count + 1u) << BUSTER_WF_IR_CALL_ABI_SHIFT;
        bool more = true;
        while (ok && more)
        {
            uint64_t size = 0u;
            uint64_t cls = 0u;
            ok = wf_ir_read_u64(lx, &size) && wf_ir_consume_ch(lx, ':') && wf_ir_read_u64(lx, &cls) &&
                 fn->const_pool_count < fn->const_pool_cap;
            if (ok)
            {
                fn->const_pool[fn->const_pool_count] = (WfOptConst128){ .lo = size, .hi = cls };
                fn->const_pool_count += 1u;
                more = wf_ir_consume_ch(lx, ',');
            }
        }
    }
    if (!ok)
    {
        wf_ir_lex_err(lx, "expected signs, or sizes and classes, after a call");
    }
    return ok;
}

static bool wf_ir_parse_func_body(WfIrLex* lx, WfOptIrArena* pscratch, WfOptModule* mod, WfOptFunc* fn,
                                  bool explicit_cfg_flags)
{
    bool ok = false;
    const size_t scratch_mark = pscratch->used;
    const uint32_t max_bb = 16384u;
    const uint32_t max_inst = BUSTER_WF_IR_TEXT_ROWS;
    const uint32_t max_extra = 32768u;
    WfOptFunc tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.sym_id = fn->sym_id;
    tmp.ret_ty = fn->ret_ty;
    tmp.ret_agg_size = fn->ret_agg_size;
    tmp.flags = fn->flags;
    tmp.param_off = fn->param_off;
    tmp.param_count = fn->param_count;
    tmp.loop_count = fn->loop_count;

    tmp.blocks = (WfOptBlock*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_bb * sizeof(WfOptBlock), 64u); // each is cleared at its label
    tmp.insts = (WfOptInst*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_inst * sizeof(WfOptInst), 64u);
    tmp.aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_inst * sizeof(WfOptInstAux), 64u);
    tmp.phi_args = (uint32_t*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_extra * sizeof(uint32_t), 64u);
    tmp.call_args = (uint32_t*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_extra * sizeof(uint32_t), 64u);
    tmp.switch_cases = (WfOptSwitchCase*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_extra * sizeof(WfOptSwitchCase), 64u);
    tmp.ind_targets = (WfOptIndTarget*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_extra * sizeof(WfOptIndTarget), 64u);
    tmp.const_pool = (WfOptConst128*)wf_opt_ir_arena_alloc(pscratch, (size_t)256u * sizeof(WfOptConst128), 64u);
    tmp.home_tys = (uint8_t*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_extra, 64u);
    tmp.home_writes = (WfOptHomeWrite*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_extra * sizeof(WfOptHomeWrite), 64u);
    uint32_t* const numbers = (uint32_t*)wf_opt_ir_arena_alloc(pscratch, (size_t)max_inst * sizeof(uint32_t), 64u); // what val_map has for each row
    uint32_t* const val_map = lx->values;
    uint32_t numbered = 0u;
    tmp.block_cap = max_bb;
    tmp.inst_cap = max_inst;
    tmp.phi_arg_cap = max_extra;
    tmp.call_arg_cap = max_extra;
    tmp.switch_case_cap = max_extra;
    tmp.ind_target_cap = max_extra;
    tmp.const_pool_cap = 256u;
    tmp.home_cap = max_extra;
    tmp.home_write_cap = max_extra;

    if (tmp.blocks == NULL || tmp.insts == NULL || tmp.aux == NULL || tmp.phi_args == NULL ||
        tmp.call_args == NULL || tmp.switch_cases == NULL || tmp.ind_targets == NULL ||
        tmp.const_pool == NULL || tmp.home_tys == NULL || tmp.home_writes == NULL || numbers == NULL)
    {
        wf_ir_lex_err(lx, "parser scratch arena exhausted");
    }
    else
    {
        bool saw_explicit_ord = false;
        bool body_ok = true;
        uint32_t cur_bb = BUSTER_WF_IR_BB_NONE;

        if (wf_ir_consume_kw(lx, "homes"))
        {
            if (!wf_ir_consume_ch(lx, '['))
            {
                wf_ir_lex_err(lx, "expected '[' after 'homes'");
                body_ok = false;
            }
            else if (!wf_ir_consume_ch(lx, ']'))
            {
                bool more_h = true;
                while (body_ok && more_h)
                {
                    const char* tw = NULL;
                    uint32_t tlen = 0u;
                    if (!wf_ir_read_word(lx, &tw, &tlen))
                    {
                        wf_ir_lex_err(lx, "expected home type");
                        body_ok = false;
                        break;
                    }
                    const uint8_t ht = wf_ir_parse_type_word(tw, tlen);
                    if (ht >= WF_IR_TY_COUNT || tmp.home_count >= tmp.home_cap)
                    {
                        wf_ir_lex_err(lx, "invalid home type or home overflow");
                        body_ok = false;
                        break;
                    }
                    tmp.home_tys[tmp.home_count++] = ht;
                    more_h = wf_ir_consume_ch(lx, ',');
                }
                if (body_ok && !wf_ir_consume_ch(lx, ']'))
                {
                    wf_ir_lex_err(lx, "expected ']' after homes list");
                    body_ok = false;
                }
            }
        }

        while (body_ok && !lx->failed)
        {
            wf_ir_skip_ws(lx);
            if (lx->pos >= lx->len)
            {
                wf_ir_lex_err(lx, "unexpected EOF inside function body");
                body_ok = false;
                break;
            }
            if (lx->s[lx->pos] == '}')
            {
                lx->pos += 1u;
                break;
            }

            // Check for basic block label: bbN [addr_taken]:
            if (lx->pos + 2u < lx->len && lx->s[lx->pos] == 'b' && lx->s[lx->pos + 1u] == 'b' &&
                lx->s[lx->pos + 2u] >= '0' && lx->s[lx->pos + 2u] <= '9')
            {
                lx->pos += 2u;
                uint64_t bnum = 0u;
                if (!wf_ir_read_u64(lx, &bnum) || bnum != (uint64_t)tmp.block_count || tmp.block_count >= tmp.block_cap)
                {
                    wf_ir_lex_err(lx, "block labels must be sequential bb0, bb1, ...");
                    body_ok = false;
                    break;
                }
                cur_bb = tmp.block_count;
                tmp.block_count += 1u;
                WfOptBlock* const blk = &tmp.blocks[cur_bb];
                memset(blk, 0, sizeof(*blk));
                blk->inst_off = tmp.inst_count;
                blk->dom_parent = UINT32_MAX;
                if (wf_ir_consume_ch(lx, '['))
                {
                    if (wf_ir_consume_kw(lx, "addr_taken"))
                    {
                        blk->flags |= BUSTER_WF_BB_ADDR_TAKEN;
                        fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
                    }
                    if (!wf_ir_consume_ch(lx, ']'))
                    {
                        wf_ir_lex_err(lx, "expected ']' after block attributes");
                        body_ok = false;
                        break;
                    }
                }
                if (!wf_ir_consume_ch(lx, ':'))
                {
                    wf_ir_lex_err(lx, "expected ':' after block label");
                    body_ok = false;
                    break;
                }
                continue;
            }

            if (cur_bb == BUSTER_WF_IR_BB_NONE || tmp.inst_count >= tmp.inst_cap)
            {
                wf_ir_lex_err(lx, "instruction outside basic block or inst overflow");
                body_ok = false;
                break;
            }

            if (wf_ir_consume_kw(lx, "home_write"))
            {
                const uint32_t hraw = wf_ir_parse_val_id(lx);
                if (lx->failed || (hraw & BUSTER_WF_IR_TEXT_HOME_TAG) == 0u || !wf_ir_consume_ch(lx, '='))
                {
                    wf_ir_lex_err(lx, "expected 'home_write %hN = %val'");
                    body_ok = false;
                    break;
                }
                const uint32_t vraw = wf_ir_parse_val_id(lx);
                const uint32_t hid = hraw & ~BUSTER_WF_IR_TEXT_HOME_TAG;
                WfOptBlock* const blk = &tmp.blocks[cur_bb];
                if (lx->failed || hid >= tmp.home_count || tmp.home_write_count >= tmp.home_write_cap)
                {
                    wf_ir_lex_err(lx, "home_write target out of range or overflow");
                    body_ok = false;
                    break;
                }
                if (blk->hw_count == 0u)
                {
                    blk->hw_off = tmp.home_write_count;
                }
                else if (blk->hw_off + blk->hw_count != tmp.home_write_count)
                {
                    wf_ir_lex_err(lx, "home_write entries in a block must be contiguous");
                    body_ok = false;
                    break;
                }
                tmp.home_writes[tmp.home_write_count++] = (WfOptHomeWrite){ hid, vraw };
                blk->hw_count += 1u;
                continue;
            }

            const uint32_t iid = tmp.inst_count;
            WfOptInst* const inst = &tmp.insts[iid];
            WfOptInstAux* const aux = &tmp.aux[iid];
            memset(inst, 0, sizeof(*inst));
            memset(aux, 0, sizeof(*aux));
            inst->op0 = BUSTER_WF_IR_VAL_NONE;
            inst->op1 = BUSTER_WF_IR_VAL_NONE;
            inst->op2 = BUSTER_WF_IR_VAL_NONE;

            // Optional "%N:ty = " prefix (supports both canonical printed IDs and dense hand-authored %0,%1,...)
            if (lx->s[lx->pos] == '%')
            {
                const uint32_t parsed_id = wf_ir_parse_val_id(lx);
                if (lx->failed || (parsed_id & BUSTER_WF_IR_TEXT_HOME_TAG) != 0u || parsed_id >= max_inst ||
                    val_map[parsed_id] != BUSTER_WF_IR_VAL_NONE || !wf_ir_consume_ch(lx, ':'))
                {
                    wf_ir_lex_err(lx, "duplicate/out-of-range %value ID or missing ':'");
                    body_ok = false;
                    break;
                }
                val_map[parsed_id] = iid;
                numbers[numbered] = parsed_id;
                numbered += 1u;
                const char* tw = NULL;
                uint32_t tlen = 0u;
                if (!wf_ir_read_word(lx, &tw, &tlen))
                {
                    wf_ir_lex_err(lx, "expected instruction result type");
                    body_ok = false;
                    break;
                }
                inst->ty = wf_ir_parse_type_word(tw, tlen);
                if (inst->ty >= WF_IR_TY_COUNT || !wf_ir_consume_ch(lx, '='))
                {
                    wf_ir_lex_err(lx, "invalid instruction type or missing '='");
                    body_ok = false;
                    break;
                }
            }
            else
            {
                inst->ty = WF_IR_TY_VOID;
            }

            const char* opw = NULL;
            uint32_t oplen = 0u;
            if (!wf_ir_read_word(lx, &opw, &oplen) || !wf_ir_parse_op_and_flags(opw, oplen, &inst->op, &inst->flags))
            {
                wf_ir_lex_err(lx, "unknown opcode or flag suffix");
                body_ok = false;
                break;
            }

            if (inst->op < WF_IR_OP_COUNT && (wf_ir_op_traits[inst->op] & WF_IR_TR_PLAIN_TEXT) != 0u)
            {
                const uint32_t nops = (uint32_t)wf_ir_op_operand_count_tbl[inst->op];
                if (nops >= 1u)
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                }
                if (nops >= 2u && body_ok)
                {
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, nops == 2u ? "expected ',' in binary op" : "expected first ',' in ternary op");
                        body_ok = false;
                    }
                    else
                    {
                        inst->op1 = wf_ir_parse_val_id(lx);
                    }
                }
                if (nops >= 3u && body_ok)
                {
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected second ',' in ternary op");
                        body_ok = false;
                    }
                    else
                    {
                        inst->op2 = wf_ir_parse_val_id(lx);
                        aux->imm_u64 = inst->op == WF_IR_OP_MEMCPY ? wf_ir_aux_pack(0u, wf_ir_parse_piece(lx)) : aux->imm_u64;
                    }
                }
            }
            else
            {
                switch (inst->op)
                {
                case WF_IR_OP_PARAM:
                {
                    uint64_t idx = 0u;
                    uint64_t asz = 0u;
                    if (!wf_ir_read_u64(lx, &idx))
                    {
                        wf_ir_lex_err(lx, "expected param index");
                        body_ok = false;
                        break;
                    }
                    if (wf_ir_consume_kw(lx, "size"))
                    {
                        if (!wf_ir_read_u64(lx, &asz))
                        {
                            wf_ir_lex_err(lx, "expected agg param size");
                            body_ok = false;
                            break;
                        }
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)idx, (uint32_t)asz);
                    aux->meta = wf_ir_parse_abi(lx);
                    break;
                }
                case WF_IR_OP_ICONST:
                {
                    int64_t iv = 0;
                    if (!wf_ir_read_i64(lx, &iv))
                    {
                        wf_ir_lex_err(lx, "expected integer constant");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = (uint64_t)iv;
                    break;
                }
                case WF_IR_OP_FCONST:
                {
                    uint64_t lo = 0u;
                    if (!wf_ir_read_u64(lx, &lo))
                    {
                        wf_ir_lex_err(lx, "expected float hex constant");
                        body_ok = false;
                        break;
                    }
                    if (wf_ir_fconst_is_pooled(inst->ty))
                    {
                        // Two words, or for a vector of more than 16 bytes as many pairs as follow.
                        const bool wide = wf_ir_type_is_wide_vec(inst->ty);
                        const uint32_t cidx = tmp.const_pool_count;
                        uint32_t pieces = 0u;
                        bool more = true;
                        while (more)
                        {
                            uint64_t hi = 0u;
                            more = (pieces == 0u || wf_ir_read_u64(lx, &lo)) && wf_ir_read_u64(lx, &hi) && tmp.const_pool_count < tmp.const_pool_cap;
                            if (!more)
                            {
                                wf_ir_lex_err(lx, "expected second hex word for a constant of 16 bytes");
                                body_ok = false;
                            }
                            else
                            {
                                tmp.const_pool[tmp.const_pool_count] = (WfOptConst128){ .lo = lo, .hi = hi };
                                tmp.const_pool_count += 1u;
                                pieces += 1u;
                                wf_ir_skip_ws(lx);
                                more = wide && lx->pos < lx->len && lx->s[lx->pos] >= '0' && lx->s[lx->pos] <= '9';
                            }
                        }
                        aux->imm_u64 = wf_ir_aux_pack(cidx, wide ? pieces : 0u);
                    }
                    else
                    {
                        aux->imm_u64 = lo;
                    }
                    break;
                }
                case WF_IR_OP_SYMADDR:
                {
                    const uint32_t sid = wf_ir_parse_sym_ref(lx, mod);
                    aux->imm_u64 = wf_ir_aux_pack(sid, 0u);
                    break;
                }
                case WF_IR_OP_BLOCKADDR:
                {
                    uint32_t tbb = 0u;
                    uint32_t tord = UINT32_MAX;
                    if (wf_ir_parse_bb_edge(lx, &tbb, &tord, NULL))
                    {
                        aux->imm_u64 = wf_ir_aux_pack(tbb, 0u);
                    }
                    break;
                }
                case WF_IR_OP_ALLOCA:
                {
                    uint64_t sz = 0u;
                    uint64_t al = 1u;
                    uint16_t page_end = 0u;
                    if (wf_ir_consume_kw(lx, "dyn"))
                    {
                        const uint32_t dv = wf_ir_parse_val_id(lx);
                        if (dv == BUSTER_WF_IR_VAL_NONE)
                        {
                            body_ok = false;
                            break;
                        }
                        inst->op0 = dv;
                    }
                    if (!wf_ir_consume_kw(lx, "size") || !wf_ir_read_u64(lx, &sz))
                    {
                        wf_ir_lex_err(lx, "expected alloca size");
                        body_ok = false;
                        break;
                    }
                    if (wf_ir_consume_kw(lx, "align"))
                    {
                        if (!wf_ir_read_u64(lx, &al))
                        {
                            wf_ir_lex_err(lx, "expected alloca align");
                            body_ok = false;
                            break;
                        }
                    }
                    if (wf_ir_consume_kw(lx, "page_end"))
                    {
                        page_end = 1u;
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)sz, (uint32_t)al);
                    aux->meta = wf_ir_meta_pack((uint16_t)al, page_end);
                    break;
                }
                case WF_IR_OP_PHI2:
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in phi2");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    tmp.blocks[cur_bb].phi_count += 1u;
                    break;
                case WF_IR_OP_PHI:
                {
                    const uint32_t off = tmp.phi_arg_count;
                    uint32_t cnt = 0u;
                    while (body_ok && !lx->failed)
                    {
                        const uint32_t v = wf_ir_parse_val_id(lx);
                        if (lx->failed || tmp.phi_arg_count >= tmp.phi_arg_cap)
                        {
                            body_ok = false;
                            break;
                        }
                        tmp.phi_args[tmp.phi_arg_count++] = v;
                        cnt += 1u;
                        if (!wf_ir_consume_ch(lx, ','))
                        {
                            break;
                        }
                    }
                    aux->imm_u64 = wf_ir_aux_pack(off, cnt);
                    tmp.blocks[cur_bb].phi_count += 1u;
                    break;
                }
                case WF_IR_OP_ICMP:
                {
                    const char* pw = NULL;
                    uint32_t plen = 0u;
                    uint32_t pred = WF_IR_ICMP_COUNT;
                    if (wf_ir_read_word(lx, &pw, &plen))
                    {
                        for (uint32_t k = 0u; k < WF_IR_ICMP_COUNT; k += 1u)
                        {
                            if (wf_ir_word_eq(pw, plen, wf_ir_icmp_names[k]))
                            {
                                pred = k;
                                break;
                            }
                        }
                    }
                    if (pred >= WF_IR_ICMP_COUNT)
                    {
                        wf_ir_lex_err(lx, "invalid icmp predicate");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack(pred, 0u);
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in icmp");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    break;
                }
                case WF_IR_OP_FCMP:
                {
                    const char* pw = NULL;
                    uint32_t plen = 0u;
                    uint32_t pred = WF_IR_FCMP_COUNT;
                    uint32_t sig = 0u;
                    if (wf_ir_read_word(lx, &pw, &plen))
                    {
                        if (plen > 1u && pw[0] == 's')
                        {
                            sig = BUSTER_WF_IR_FCMP_SIGNAL;
                            pw += 1;
                            plen -= 1u;
                        }
                        for (uint32_t k = 0u; k < WF_IR_FCMP_COUNT; k += 1u)
                        {
                            if (wf_ir_word_eq(pw, plen, wf_ir_fcmp_names[k]))
                            {
                                pred = k;
                                break;
                            }
                        }
                    }
                    if (pred >= WF_IR_FCMP_COUNT)
                    {
                        wf_ir_lex_err(lx, "invalid fcmp predicate");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack(pred | sig, 0u);
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in fcmp");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    break;
                }
                case WF_IR_OP_VA_ARG:
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (wf_ir_consume_kw(lx, "size"))
                    {
                        uint64_t sz = 0u;
                        if (wf_ir_read_u64(lx, &sz))
                        {
                            aux->imm_u64 = wf_ir_aux_pack((uint32_t)sz, 0u);
                        }
                    }
                    aux->meta = wf_ir_parse_abi(lx);
                    break;
                case WF_IR_OP_LOAD:
                case WF_IR_OP_ATOMIC_LOAD:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    uint64_t al = 0u;
                    uint64_t aid = 0u;
                    if (wf_ir_consume_kw(lx, "align"))
                    {
                        (void)wf_ir_read_u64(lx, &al);
                    }
                    if (wf_ir_consume_kw(lx, "alias"))
                    {
                        (void)wf_ir_read_u64(lx, &aid);
                    }
                    aux->meta = wf_ir_meta_pack((uint16_t)al, 0u);
                    aux->alias_id = (uint32_t)aid;
                    break;
                }
                case WF_IR_OP_STORE:
                case WF_IR_OP_ATOMIC_STORE:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in store");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    uint64_t al = 0u;
                    uint64_t aid = 0u;
                    if (wf_ir_consume_kw(lx, "align"))
                    {
                        (void)wf_ir_read_u64(lx, &al);
                    }
                    if (wf_ir_consume_kw(lx, "alias"))
                    {
                        (void)wf_ir_read_u64(lx, &aid);
                    }
                    aux->meta = wf_ir_meta_pack((uint16_t)al, 0u);
                    aux->alias_id = (uint32_t)aid;
                    break;
                }
                case WF_IR_OP_AGG_LOAD:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    uint64_t sz = 0u;
                    uint64_t al = 1u;
                    uint64_t aid = 0u;
                    if (!wf_ir_consume_kw(lx, "size") || !wf_ir_read_u64(lx, &sz))
                    {
                        wf_ir_lex_err(lx, "expected size in agg.load");
                        body_ok = false;
                        break;
                    }
                    const uint32_t piece = wf_ir_parse_piece(lx);
                    if (wf_ir_consume_kw(lx, "align"))
                    {
                        (void)wf_ir_read_u64(lx, &al);
                    }
                    if (wf_ir_consume_kw(lx, "alias"))
                    {
                        (void)wf_ir_read_u64(lx, &aid);
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)sz, piece);
                    aux->meta = wf_ir_meta_pack((uint16_t)al, 0u);
                    aux->alias_id = (uint32_t)aid;
                    break;
                }
                case WF_IR_OP_AGG_STORE:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in agg.store");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    uint64_t sz = 0u;
                    uint64_t al = 1u;
                    uint64_t aid = 0u;
                    if (!wf_ir_consume_kw(lx, "size") || !wf_ir_read_u64(lx, &sz))
                    {
                        wf_ir_lex_err(lx, "expected size in agg.store");
                        body_ok = false;
                        break;
                    }
                    const uint32_t piece = wf_ir_parse_piece(lx);
                    if (wf_ir_consume_kw(lx, "align"))
                    {
                        (void)wf_ir_read_u64(lx, &al);
                    }
                    if (wf_ir_consume_kw(lx, "alias"))
                    {
                        (void)wf_ir_read_u64(lx, &aid);
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)sz, piece);
                    aux->meta = wf_ir_meta_pack((uint16_t)al, 0u);
                    aux->alias_id = (uint32_t)aid;
                    break;
                }
                case WF_IR_OP_AGG_GET:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    uint64_t off = 0u;
                    if (!wf_ir_consume_ch(lx, ',') || !wf_ir_read_u64(lx, &off))
                    {
                        wf_ir_lex_err(lx, "expected ', offset' in agg.get");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)off, 0u);
                    break;
                }
                case WF_IR_OP_AGG_MAKE:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    uint64_t off = 0u;
                    uint64_t sz = 0u;
                    if (wf_ir_consume_kw(lx, "off") && !wf_ir_read_u64(lx, &off))
                    {
                        wf_ir_lex_err(lx, "expected offset in agg.make");
                        body_ok = false;
                        break;
                    }
                    if (!wf_ir_consume_kw(lx, "size") || !wf_ir_read_u64(lx, &sz))
                    {
                        wf_ir_lex_err(lx, "expected size in agg.make");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)sz, (uint32_t)off);
                    break;
                }
                case WF_IR_OP_AGG_MAKE2:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in agg.make2");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    uint64_t sz = 0u;
                    if (!wf_ir_consume_kw(lx, "size") || !wf_ir_read_u64(lx, &sz))
                    {
                        wf_ir_lex_err(lx, "expected size in agg.make2");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)sz, 0u);
                    break;
                }
                case WF_IR_OP_ATOMIC_RMW:
                {
                    const char* rw = NULL;
                    uint32_t rlen = 0u;
                    uint32_t rmw = WF_IR_RMW_COUNT;
                    if (wf_ir_read_word(lx, &rw, &rlen))
                    {
                        for (uint32_t k = 0u; k < WF_IR_RMW_COUNT; k += 1u)
                        {
                            if (wf_ir_word_eq(rw, rlen, wf_ir_rmw_names[k]))
                            {
                                rmw = k;
                                break;
                            }
                        }
                    }
                    if (rmw >= WF_IR_RMW_COUNT)
                    {
                        wf_ir_lex_err(lx, "invalid atomic.rmw sub-op");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack(rmw, 0u);
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in atomic.rmw");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    uint64_t al = 0u;
                    uint64_t aid = 0u;
                    if (wf_ir_consume_kw(lx, "align"))
                    {
                        (void)wf_ir_read_u64(lx, &al);
                    }
                    if (wf_ir_consume_kw(lx, "alias"))
                    {
                        (void)wf_ir_read_u64(lx, &aid);
                    }
                    aux->meta = wf_ir_meta_pack((uint16_t)al, 0u);
                    aux->alias_id = (uint32_t)aid;
                    break;
                }
                case WF_IR_OP_ATOMIC_CAS:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in atomic.cas");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected second ',' in atomic.cas");
                        body_ok = false;
                        break;
                    }
                    inst->op2 = wf_ir_parse_val_id(lx);
                    uint64_t al = 0u;
                    uint64_t aid = 0u;
                    if (wf_ir_consume_kw(lx, "align"))
                    {
                        (void)wf_ir_read_u64(lx, &al);
                    }
                    if (wf_ir_consume_kw(lx, "alias"))
                    {
                        (void)wf_ir_read_u64(lx, &aid);
                    }
                    aux->meta = wf_ir_meta_pack((uint16_t)al, 0u);
                    aux->alias_id = (uint32_t)aid;
                    break;
                }
                case WF_IR_OP_LOAD_ALIGNED_PAGE:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in load.aligned_page");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected second ',' in load.aligned_page");
                        body_ok = false;
                        break;
                    }
                    inst->op2 = wf_ir_parse_val_id(lx);
                    uint64_t blk_b = 64u;
                    uint64_t elem_b = 1u;
                    uint64_t aid = 0u;
                    if (!wf_ir_consume_kw(lx, "block") || !wf_ir_read_u64(lx, &blk_b) ||
                        !wf_ir_consume_kw(lx, "elem") || !wf_ir_read_u64(lx, &elem_b))
                    {
                        wf_ir_lex_err(lx, "expected block/elem in load.aligned_page");
                        body_ok = false;
                        break;
                    }
                    if (wf_ir_consume_kw(lx, "alias"))
                    {
                        (void)wf_ir_read_u64(lx, &aid);
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)blk_b, (uint32_t)elem_b);
                    aux->alias_id = (uint32_t)aid;
                    break;
                }
                case WF_IR_OP_INLINE_ASM:
                    aux->imm_u64 = wf_ir_consume_kw(lx, wf_ir_x86_names[WF_X86_PAUSE]) ? (uint64_t)WF_X86_PAUSE
                                   : wf_ir_consume_kw(lx, wf_ir_x86_names[WF_X86_HLT])  ? (uint64_t)WF_X86_HLT
                                                                                        : 0u;
                    break;
                case WF_IR_OP_X86_UN:
                case WF_IR_OP_X86_BIN:
                case WF_IR_OP_X86_SYS:
                case WF_IR_OP_X86_NUL:
                {
                    const char* name = NULL;
                    uint32_t name_len = 0u;
                    const bool named = wf_ir_read_word(lx, &name, &name_len);
                    uint32_t insn = 0u;
                    while (named && insn < WF_X86_COUNT &&
                           (strlen(wf_ir_x86_names[insn]) != name_len || memcmp(wf_ir_x86_names[insn], name, name_len) != 0))
                    {
                        insn += 1u;
                    }
                    inst->op0 = named && inst->op != WF_IR_OP_X86_NUL ? wf_ir_parse_val_id(lx) : BUSTER_WF_IR_VAL_NONE;
                    const bool two = inst->op == WF_IR_OP_X86_BIN;
                    if (!named || insn == WF_X86_COUNT || (two && !wf_ir_consume_ch(lx, ',')))
                    {
                        wf_ir_lex_err(lx, "expected an instruction and its operands");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = two ? wf_ir_parse_val_id(lx) : BUSTER_WF_IR_VAL_NONE;
                    uint64_t imm = 0u;
                    if (insn == WF_X86_VPCMPUB && (!wf_ir_consume_kw(lx, "imm") || !wf_ir_read_u64(lx, &imm) || imm > UINT8_MAX))
                    {
                        wf_ir_lex_err(lx, "expected a comparison's immediate");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack(wf_ir_vec_pack(insn, (uint32_t)imm), 0u);
                    break;
                }
                case WF_IR_OP_VEC_UN:
                case WF_IR_OP_VEC_BIN:
                case WF_IR_OP_VEC_CMP:
                case WF_IR_OP_VEC_TER:
                case WF_IR_OP_VEC_LOAD:
                case WF_IR_OP_VEC_STORE:
                case WF_IR_OP_VEC_GATHER:
                case WF_IR_OP_VEC_SCATTER:
                {
                    const char* name = NULL;
                    uint32_t name_len = 0u;
                    const bool named = wf_ir_read_word(lx, &name, &name_len);
                    uint32_t what = 0u;
                    uint64_t imm = 0u;
                    while (named && what < WF_VEC_COUNT &&
                           (strlen(wf_ir_vec_names[what]) != name_len || memcmp(wf_ir_vec_names[what], name, name_len) != 0))
                    {
                        what += 1u;
                    }
                    uint32_t operands[3] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                    bool listed = named && what < WF_VEC_COUNT;
                    for (uint32_t k = 0u; k < wf_ir_op_operand_count_tbl[inst->op] && listed; k += 1u)
                    {
                        listed = k == 0u || wf_ir_consume_ch(lx, ',');
                        operands[k] = listed ? wf_ir_parse_val_id(lx) : BUSTER_WF_IR_VAL_NONE;
                    }
                    if (!listed)
                    {
                        wf_ir_lex_err(lx, "expected a vector operation and its operands");
                        body_ok = false;
                        break;
                    }
                    inst->op0 = operands[0];
                    inst->op1 = operands[1];
                    inst->op2 = operands[2];
                    if (!wf_ir_consume_kw(lx, "imm") || !wf_ir_read_u64(lx, &imm) || imm > UINT8_MAX)
                    {
                        wf_ir_lex_err(lx, "expected a vector operation's immediate");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack(wf_ir_vec_pack(what, (uint32_t)imm), 0u);
                    break;
                }
                case WF_IR_OP_VEXTRACT_LANE:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    uint64_t lane = 0u;
                    uint64_t elem = 1u;
                    if (!wf_ir_consume_kw(lx, "lane") || !wf_ir_read_u64(lx, &lane) ||
                        !wf_ir_consume_kw(lx, "elem") || !wf_ir_read_u64(lx, &elem))
                    {
                        wf_ir_lex_err(lx, "expected lane/elem in vextract");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)lane, (uint32_t)elem);
                    break;
                }
                case WF_IR_OP_VINSERT_LANE:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, ','))
                    {
                        wf_ir_lex_err(lx, "expected ',' in vinsert");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = wf_ir_parse_val_id(lx);
                    uint64_t lane = 0u;
                    uint64_t elem = 1u;
                    if (!wf_ir_consume_kw(lx, "lane") || !wf_ir_read_u64(lx, &lane) ||
                        !wf_ir_consume_kw(lx, "elem") || !wf_ir_read_u64(lx, &elem))
                    {
                        wf_ir_lex_err(lx, "expected lane/elem in vinsert");
                        body_ok = false;
                        break;
                    }
                    aux->imm_u64 = wf_ir_aux_pack((uint32_t)lane, (uint32_t)elem);
                    break;
                }
                case WF_IR_OP_CALL:
                case WF_IR_OP_SYSCALL:
                {
                    const uint32_t sid = inst->op == WF_IR_OP_CALL ? wf_ir_parse_sym_ref(lx, mod) : 0u;
                    uint32_t off = 0u;
                    uint32_t cnt = 0u;
                    if (!lx->failed && wf_ir_parse_call_arglist(lx, &tmp, &off, &cnt))
                    {
                        aux->alias_id = sid;
                        aux->imm_u64 = wf_ir_aux_pack(off, cnt);
                        body_ok = wf_ir_parse_call_abi(lx, &tmp, aux);
                    }
                    else
                    {
                        body_ok = false;
                    }
                    break;
                }
                case WF_IR_OP_CALL_IND:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    uint32_t off = 0u;
                    uint32_t cnt = 0u;
                    if (!lx->failed && wf_ir_parse_call_arglist(lx, &tmp, &off, &cnt))
                    {
                        aux->imm_u64 = wf_ir_aux_pack(off, cnt);
                        if (wf_ir_consume_kw(lx, "sig"))
                        {
                            uint64_t sig = 0u;
                            (void)wf_ir_read_u64(lx, &sig);
                            aux->alias_id = (uint32_t)sig;
                        }
                        body_ok = wf_ir_parse_call_abi(lx, &tmp, aux);
                    }
                    else
                    {
                        body_ok = false;
                    }
                    break;
                }
                case WF_IR_OP_BR:
                {
                    uint32_t tbb = 0u;
                    uint32_t ord = UINT32_MAX;
                    if (wf_ir_parse_bb_edge(lx, &tbb, &ord, &saw_explicit_ord))
                    {
                        aux->imm_u64 = wf_ir_aux_pack(tbb, ord);
                    }
                    break;
                }
                case WF_IR_OP_COND_BR:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    uint32_t tbb = 0u;
                    uint32_t fbb = 0u;
                    uint32_t tord = UINT32_MAX;
                    uint32_t ford = UINT32_MAX;
                    if (!wf_ir_consume_ch(lx, ',') || !wf_ir_parse_bb_edge(lx, &tbb, &tord, &saw_explicit_ord) ||
                        !wf_ir_consume_ch(lx, ',') || !wf_ir_parse_bb_edge(lx, &fbb, &ford, &saw_explicit_ord))
                    {
                        body_ok = false;
                        break;
                    }
                    inst->op1 = tbb;
                    inst->op2 = fbb;
                    aux->imm_u64 = wf_ir_aux_pack(tord, ford);
                    break;
                }
                case WF_IR_OP_BR_TABLE:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    uint32_t dbb = 0u;
                    uint32_t dord = UINT32_MAX;
                    if (!wf_ir_consume_ch(lx, ',') || !wf_ir_consume_kw(lx, "default") ||
                        !wf_ir_parse_bb_edge(lx, &dbb, &dord, &saw_explicit_ord) || !wf_ir_consume_ch(lx, '['))
                    {
                        wf_ir_lex_err(lx, "malformed br_table");
                        body_ok = false;
                        break;
                    }
                    inst->op1 = dbb;
                    inst->op2 = dord;
                    const uint32_t off = tmp.switch_case_count;
                    uint32_t cnt = 0u;
                    if (!wf_ir_peek_ch(lx, ']'))
                    {
                        while (body_ok && !lx->failed)
                        {
                            int64_t cv = 0;
                            uint32_t cbb = 0u;
                            uint32_t cord = UINT32_MAX;
                            if (!wf_ir_read_i64(lx, &cv))
                            {
                                wf_ir_lex_err(lx, "expected switch case value");
                                body_ok = false;
                                break;
                            }
                            wf_ir_skip_ws(lx);
                            if (lx->pos + 2u > lx->len || lx->s[lx->pos] != '=' || lx->s[lx->pos + 1u] != '>')
                            {
                                wf_ir_lex_err(lx, "expected '=>' in br_table");
                                body_ok = false;
                                break;
                            }
                            lx->pos += 2u;
                            if (!wf_ir_parse_bb_edge(lx, &cbb, &cord, &saw_explicit_ord) ||
                                tmp.switch_case_count >= tmp.switch_case_cap)
                            {
                                body_ok = false;
                                break;
                            }
                            WfOptSwitchCase* const sc = &tmp.switch_cases[tmp.switch_case_count++];
                            sc->value = cv;
                            sc->target_bb = cbb;
                            sc->edge_ord = cord;
                            cnt += 1u;
                            if (!wf_ir_consume_ch(lx, ','))
                            {
                                break;
                            }
                        }
                    }
                    if (!wf_ir_consume_ch(lx, ']'))
                    {
                        wf_ir_lex_err(lx, "expected ']' in br_table");
                        body_ok = false;
                    }
                    aux->imm_u64 = wf_ir_aux_pack(off, cnt);
                    break;
                }
                case WF_IR_OP_INDIRECT_BR:
                {
                    inst->op0 = wf_ir_parse_val_id(lx);
                    if (!wf_ir_consume_ch(lx, '['))
                    {
                        wf_ir_lex_err(lx, "expected '[' in indirect_br");
                        body_ok = false;
                        break;
                    }
                    const uint32_t off = tmp.ind_target_count;
                    uint32_t cnt = 0u;
                    if (!wf_ir_peek_ch(lx, ']'))
                    {
                        while (body_ok && !lx->failed)
                        {
                            uint32_t tbb = 0u;
                            uint32_t tord = UINT32_MAX;
                            if (!wf_ir_parse_bb_edge(lx, &tbb, &tord, &saw_explicit_ord) ||
                                tmp.ind_target_count >= tmp.ind_target_cap)
                            {
                                body_ok = false;
                                break;
                            }
                            tmp.ind_targets[tmp.ind_target_count].target_bb = tbb;
                            tmp.ind_targets[tmp.ind_target_count].edge_ord = tord;
                            tmp.ind_target_count += 1u;
                            cnt += 1u;
                            if (!wf_ir_consume_ch(lx, ','))
                            {
                                break;
                            }
                        }
                    }
                    if (!wf_ir_consume_ch(lx, ']'))
                    {
                        wf_ir_lex_err(lx, "expected ']' in indirect_br");
                        body_ok = false;
                    }
                    aux->imm_u64 = wf_ir_aux_pack(off, cnt);
                    break;
                }
                case WF_IR_OP_RET:
                {
                    wf_ir_skip_hws(lx);
                    if (lx->pos < lx->len && lx->s[lx->pos] == '%')
                    {
                        inst->op0 = wf_ir_parse_val_id(lx);
                        aux->meta = wf_ir_consume_kw(lx, "signed") ? BUSTER_WF_IR_RET_SIGNED : 0u;
                        aux->meta |= wf_ir_parse_abi(lx);
                    }
                    break;
                }
                default:
                    wf_ir_lex_err(lx, "unsupported opcode in parser");
                    body_ok = false;
                    break;
                }
            }
            tmp.inst_count += 1u;
            tmp.blocks[cur_bb].inst_count += 1u;
        }

        if (body_ok && !lx->failed)
        {
            // Remap all parsed %value and %hN operands from parsed_id -> actual value ID.
            for (uint32_t i = 0u; i < tmp.inst_count; i += 1u)
            {
                WfOptInst* const inst = &tmp.insts[i];
                const uint8_t op = inst->op;
                if (op >= WF_IR_OP_AGG_GET)
                {
                    tmp.flags |= BUSTER_WF_IR_FN_HAS_AGG_OPS;
                }
                if (op == WF_IR_OP_PHI2)
                {
                    // PHI2's two inline incoming values are outside its fixed operand count.
                    inst->op0 = wf_ir_remap_parsed_val(val_map, max_inst, tmp.inst_count, tmp.home_count, inst->op0);
                    inst->op1 = wf_ir_remap_parsed_val(val_map, max_inst, tmp.inst_count, tmp.home_count, inst->op1);
                }
                else if (op < WF_IR_OP_COUNT)
                {
                    const uint8_t rm = wf_ir_op_remap_tbl[op];
                    if ((rm & 0x01u) != 0u)
                    {
                        inst->op0 = wf_ir_remap_parsed_val(val_map, max_inst, tmp.inst_count, tmp.home_count, inst->op0);
                    }
                    if ((rm & 0x02u) != 0u)
                    {
                        inst->op1 = wf_ir_remap_parsed_val(val_map, max_inst, tmp.inst_count, tmp.home_count, inst->op1);
                        inst->op2 = wf_ir_remap_parsed_val(val_map, max_inst, tmp.inst_count, tmp.home_count, inst->op2);
                    }
                }
            }
            for (uint32_t i = 0u; i < tmp.phi_arg_count; i += 1u)
            {
                tmp.phi_args[i] =
                    wf_ir_remap_parsed_val(val_map, max_inst, tmp.inst_count, tmp.home_count, tmp.phi_args[i]);
            }
            for (uint32_t i = 0u; i < tmp.call_arg_count; i += 1u)
            {
                tmp.call_args[i] =
                    wf_ir_remap_parsed_val(val_map, max_inst, tmp.inst_count, tmp.home_count, tmp.call_args[i]);
            }
            for (uint32_t i = 0u; i < tmp.home_write_count; i += 1u)
            {
                tmp.home_writes[i].val =
                    wf_ir_remap_parsed_val(val_map, max_inst, tmp.inst_count, tmp.home_count, tmp.home_writes[i].val);
            }

            // Shrink-to-fit copy into mod->arena!
            fn->block_count = tmp.block_count;
            fn->block_cap = tmp.block_count == 0u ? 1u : tmp.block_count;
            fn->inst_count = tmp.inst_count;
            fn->inst_cap = tmp.inst_count == 0u ? 1u : tmp.inst_count;
            fn->phi_arg_count = tmp.phi_arg_count;
            fn->phi_arg_cap = tmp.phi_arg_count == 0u ? 1u : tmp.phi_arg_count;
            fn->call_arg_count = tmp.call_arg_count;
            fn->call_arg_cap = tmp.call_arg_count == 0u ? 1u : tmp.call_arg_count;
            fn->switch_case_count = tmp.switch_case_count;
            fn->switch_case_cap = tmp.switch_case_count == 0u ? 1u : tmp.switch_case_count;
            fn->ind_target_count = tmp.ind_target_count;
            fn->ind_target_cap = tmp.ind_target_count == 0u ? 1u : tmp.ind_target_count;
            fn->const_pool_count = tmp.const_pool_count;
            fn->const_pool_cap = tmp.const_pool_count == 0u ? 1u : tmp.const_pool_count;
            fn->home_count = tmp.home_count;
            fn->home_cap = tmp.home_count == 0u ? 1u : tmp.home_count;
            fn->home_write_count = tmp.home_write_count;
            fn->home_write_cap = tmp.home_write_count == 0u ? 1u : tmp.home_write_count;

            fn->blocks = (WfOptBlock*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->block_cap * sizeof(WfOptBlock), 64u);
            fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->inst_cap * sizeof(WfOptInst), 64u);
            fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->inst_cap * sizeof(WfOptInstAux), 64u);
            fn->phi_args = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->phi_arg_cap * sizeof(uint32_t), 64u);
            fn->call_args = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->call_arg_cap * sizeof(uint32_t), 64u);
            fn->switch_cases = (WfOptSwitchCase*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)fn->switch_case_cap * sizeof(WfOptSwitchCase), 64u);
            fn->ind_targets = (WfOptIndTarget*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)fn->ind_target_cap * sizeof(WfOptIndTarget), 64u);
            fn->const_pool = (WfOptConst128*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)fn->const_pool_cap * sizeof(WfOptConst128), 64u);
            fn->home_tys = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->home_cap, 16u);
            fn->home_writes = (WfOptHomeWrite*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)fn->home_write_cap * sizeof(WfOptHomeWrite), 16u);

            if (fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->phi_args != NULL &&
                fn->call_args != NULL && fn->switch_cases != NULL && fn->ind_targets != NULL && fn->const_pool != NULL &&
                fn->home_tys != NULL && fn->home_writes != NULL)
            {
                fn->flags |= tmp.flags;
                if (tmp.block_count != 0u)
                {
                    memcpy(fn->blocks, tmp.blocks, (size_t)tmp.block_count * sizeof(WfOptBlock));
                }
                if (tmp.inst_count != 0u)
                {
                    memcpy(fn->insts, tmp.insts, (size_t)tmp.inst_count * sizeof(WfOptInst));
                    memcpy(fn->aux, tmp.aux, (size_t)tmp.inst_count * sizeof(WfOptInstAux));
                }
                if (tmp.phi_arg_count != 0u)
                {
                    memcpy(fn->phi_args, tmp.phi_args, (size_t)tmp.phi_arg_count * sizeof(uint32_t));
                }
                if (tmp.call_arg_count != 0u)
                {
                    memcpy(fn->call_args, tmp.call_args, (size_t)tmp.call_arg_count * sizeof(uint32_t));
                }
                if (tmp.switch_case_count != 0u)
                {
                    memcpy(fn->switch_cases, tmp.switch_cases, (size_t)tmp.switch_case_count * sizeof(WfOptSwitchCase));
                }
                if (tmp.ind_target_count != 0u)
                {
                    memcpy(fn->ind_targets, tmp.ind_targets, (size_t)tmp.ind_target_count * sizeof(WfOptIndTarget));
                }
                if (tmp.const_pool_count != 0u)
                {
                    memcpy(fn->const_pool, tmp.const_pool, (size_t)tmp.const_pool_count * sizeof(WfOptConst128));
                }
                if (tmp.home_count != 0u)
                {
                    memcpy(fn->home_tys, tmp.home_tys, (size_t)tmp.home_count);
                }
                if (tmp.home_write_count != 0u)
                {
                    memcpy(fn->home_writes, tmp.home_writes, (size_t)tmp.home_write_count * sizeof(WfOptHomeWrite));
                }

                if (!saw_explicit_ord)
                {
                    ok = wf_opt_func_rebuild_cfg(&mod->arena, fn);
                }
                else
                {
                    // Preserve explicitly written edge ordinals (for lossless roundtrip & negative ordinal tests!).
                    const uint32_t nb = fn->block_count;
                    uint32_t total_edges = 0u;
                    bool cfg_ok = true;
                    for (uint32_t b = 0u; b < nb; b += 1u)
                    {
                        fn->blocks[b].pred_count = 0u;
                        fn->blocks[b].succ_count = wf_opt_term_succ_count(fn, b);
                        total_edges += fn->blocks[b].succ_count;
                    }
                    for (uint32_t b = 0u; b < nb && cfg_ok; b += 1u)
                    {
                        for (uint32_t s = 0u; s < fn->blocks[b].succ_count; s += 1u)
                        {
                            const uint32_t dst = wf_opt_term_succ_at(fn, b, s, NULL);
                            if (dst >= nb)
                            {
                                cfg_ok = false;
                                break;
                            }
                            fn->blocks[dst].pred_count += 1u;
                        }
                    }
                    const uint32_t ae = total_edges == 0u ? 1u : total_edges;
                    fn->preds = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)ae * sizeof(uint32_t), 64u);
                    fn->succs = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)ae * sizeof(uint32_t), 64u);
                    if (cfg_ok && fn->preds != NULL && fn->succs != NULL)
                    {
                        fn->pred_count = total_edges;
                        fn->pred_cap = ae;
                        fn->succ_count = total_edges;
                        fn->succ_cap = ae;
                        uint32_t poff = 0u;
                        uint32_t soff = 0u;
                        for (uint32_t b = 0u; b < nb; b += 1u)
                        {
                            fn->blocks[b].pred_off = poff;
                            for (uint32_t k = 0u; k < fn->blocks[b].pred_count; k += 1u)
                            {
                                fn->preds[poff + k] = BUSTER_WF_IR_BB_NONE;
                            }
                            poff += fn->blocks[b].pred_count;
                            fn->blocks[b].succ_off = soff;
                            soff += fn->blocks[b].succ_count;
                        }
                        for (uint32_t b = 0u; b < nb; b += 1u)
                        {
                            for (uint32_t s = 0u; s < fn->blocks[b].succ_count; s += 1u)
                            {
                                uint32_t ord = UINT32_MAX;
                                const uint32_t dst = wf_opt_term_succ_at(fn, b, s, &ord);
                                fn->succs[fn->blocks[b].succ_off + s] = dst;
                                if (ord < fn->blocks[dst].pred_count)
                                {
                                    fn->preds[fn->blocks[dst].pred_off + ord] = b;
                                }
                            }
                        }
                        ok = true;
                    }
                }
                if (ok && !explicit_cfg_flags)
                {
                    ok = wf_opt_analyze_cfg_fastpath(pscratch, fn);
                }
            }
            else
            {
                wf_ir_lex_err(lx, "module arena exhausted copying function");
            }
        }
    }
    for (uint32_t i = 0u; i < numbered; i += 1u)
    {
        val_map[numbers[i]] = BUSTER_WF_IR_VAL_NONE;
    }
    pscratch->used = scratch_mark;
    return ok;
}

static bool wf_opt_parse_ir(const char* src, size_t src_len, WfOptModule* mod, char* err_buf, size_t err_cap)
{
    bool ok = false;
    if (err_buf != NULL && err_cap != 0u)
    {
        err_buf[0] = '\0';
    }
    WfOptIrArena pscratch;
    uint32_t places = 64u;
    while (places < 2u * mod->sym_cap)
    {
        places *= 2u;
    }
    if (wf_opt_mod_reset(mod) && wf_opt_ir_arena_init(&pscratch, (UINT64_C(8) << 20) + (places + BUSTER_WF_IR_TEXT_ROWS) * sizeof(uint32_t)))
    {
        WfIrLex lx;
        lx.names = (uint32_t*)wf_opt_ir_arena_zalloc(&pscratch, places * sizeof(uint32_t), 64u);
        lx.name_mask = places - 1u;
        lx.values = (uint32_t*)wf_opt_ir_arena_alloc(&pscratch, BUSTER_WF_IR_TEXT_ROWS * sizeof(uint32_t), 64u);
        lx.s = src;
        lx.len = src_len;
        lx.pos = 0u;
        lx.line = 1u;
        lx.err = err_buf;
        lx.err_cap = err_cap;
        lx.failed = false;

        ok = lx.names != NULL && lx.values != NULL;
        if (ok)
        {
            memset(lx.values, 0xFF, BUSTER_WF_IR_TEXT_ROWS * sizeof(uint32_t));
        }
        while (ok && !lx.failed)
        {
            wf_ir_skip_ws(&lx);
            if (lx.pos >= lx.len)
            {
                break;
            }
            if (wf_ir_consume_kw(&lx, "extern"))
            {
                if (wf_ir_consume_kw(&lx, "fn"))
                {
                    const uint32_t sid = wf_ir_parse_sym_ref(&lx, mod);
                    uint32_t poff = 0u;
                    uint32_t pcnt = 0u;
                    bool is_var = false;
                    if (lx.failed || !wf_ir_parse_sig_params(&lx, mod, &poff, &pcnt, &is_var))
                    {
                        ok = false;
                        break;
                    }
                    wf_ir_skip_ws(&lx);
                    if (lx.pos + 2u > lx.len || lx.s[lx.pos] != '-' || lx.s[lx.pos + 1u] != '>')
                    {
                        wf_ir_lex_err(&lx, "expected '->' in extern fn");
                        ok = false;
                        break;
                    }
                    lx.pos += 2u;
                    const char* rw = NULL;
                    uint32_t rlen = 0u;
                    if (!wf_ir_read_word(&lx, &rw, &rlen))
                    {
                        wf_ir_lex_err(&lx, "expected return type in extern fn");
                        ok = false;
                        break;
                    }
                    const uint8_t rty = wf_ir_parse_type_word(rw, rlen);
                    if (rty >= WF_IR_TY_COUNT)
                    {
                        wf_ir_lex_err(&lx, "invalid return type in extern fn");
                        ok = false;
                        break;
                    }
                    WfOptSymbol* const s = &mod->syms[sid];
                    s->kind = WF_IR_SYM_FUNC_EXTERN;
                    s->ret_ty = rty;
                    s->param_off = poff;
                    s->param_count = pcnt;
                    s->is_variadic = is_var ? 1u : 0u;
                    s->flags |= BUSTER_WF_IR_SYM_SIGNATURE_KNOWN;
                }
                else if (wf_ir_consume_kw(&lx, "global"))
                {
                    const uint32_t sid = wf_ir_parse_sym_ref(&lx, mod);
                    if (lx.failed)
                    {
                        ok = false;
                        break;
                    }
                    mod->syms[sid].kind = WF_IR_SYM_GLOBAL_EXTERN;
                    mod->syms[sid].ret_ty = WF_IR_TY_PTR;
                    mod->syms[sid].flags |= wf_ir_consume_kw(&lx, "tls") ? BUSTER_WF_IR_SYM_TLS : 0u;
                }
                else
                {
                    wf_ir_lex_err(&lx, "expected 'fn' or 'global' after 'extern'");
                    ok = false;
                }
            }
            else if (wf_ir_consume_kw(&lx, "global"))
            {
                const uint32_t sid = wf_ir_parse_sym_ref(&lx, mod);
                uint8_t gkind = WF_IR_SYM_GLOBAL_DATA;
                if (wf_ir_consume_kw(&lx, "rodata"))
                {
                    gkind = WF_IR_SYM_GLOBAL_RODATA;
                }
                else if (wf_ir_consume_kw(&lx, "bss"))
                {
                    gkind = WF_IR_SYM_GLOBAL_BSS;
                }
                else if (!wf_ir_consume_kw(&lx, "data"))
                {
                    wf_ir_lex_err(&lx, "expected data/rodata/bss");
                    ok = false;
                    break;
                }
                uint64_t align = 1u;
                uint64_t size = 0u;
                uint8_t gflags = 0u;
                if (wf_ir_consume_kw(&lx, "align"))
                {
                    (void)wf_ir_read_u64(&lx, &align);
                }
                if (wf_ir_consume_kw(&lx, "size"))
                {
                    (void)wf_ir_read_u64(&lx, &size);
                }
                if (wf_ir_consume_kw(&lx, "page_end"))
                {
                    gflags |= BUSTER_WF_IR_SYM_PAGE_END_GUARD;
                }
                if (wf_ir_consume_kw(&lx, "static"))
                {
                    gflags |= BUSTER_WF_IR_SYM_STATIC;
                }
                if (wf_ir_consume_kw(&lx, "tls"))
                {
                    gflags |= BUSTER_WF_IR_SYM_TLS;
                }
                WfOptSymbol* const s = &mod->syms[sid];
                s->kind = gkind;
                s->ret_ty = WF_IR_TY_PTR;
                s->align = align == 0u ? 1u : (uint32_t)align;
                s->data_size = (uint32_t)size;
                s->data_off = UINT32_MAX;
                s->flags |= gflags;
                if (wf_ir_consume_ch(&lx, '='))
                {
                    if (!wf_ir_consume_kw(&lx, "hex") || !wf_ir_consume_ch(&lx, '"'))
                    {
                        wf_ir_lex_err(&lx, "expected hex \"...\" initializer");
                        ok = false;
                        break;
                    }
                    const uint32_t doff = mod->data_used;
                    uint32_t dbytes = 0u;
                    while (lx.pos < lx.len && lx.s[lx.pos] != '"')
                    {
                        uint8_t hi = 0u;
                        uint8_t lo = 0u;
                        if (lx.pos + 2u > lx.len || !wf_ir_parse_hex_nibble(lx.s[lx.pos], &hi) ||
                            !wf_ir_parse_hex_nibble(lx.s[lx.pos + 1u], &lo) || mod->data_used >= mod->data_cap)
                        {
                            wf_ir_lex_err(&lx, "malformed hex byte in global");
                            ok = false;
                            break;
                        }
                        mod->data_pool[mod->data_used++] = (uint8_t)((hi << 4) | lo);
                        lx.pos += 2u;
                        dbytes += 1u;
                    }
                    if (!ok || !wf_ir_consume_ch(&lx, '"'))
                    {
                        ok = false;
                        break;
                    }
                    s->data_off = doff;
                    if (s->data_size == 0u)
                    {
                        s->data_size = dbytes;
                    }
                }
                while (ok && wf_ir_consume_kw(&lx, "reloc"))
                {
                    uint64_t boff = 0u;
                    int64_t add = 0;
                    if (!wf_ir_read_u64(&lx, &boff) || !wf_ir_consume_ch(&lx, ':'))
                    {
                        wf_ir_lex_err(&lx, "malformed global reloc");
                        ok = false;
                        break;
                    }
                    const bool label = wf_ir_consume_kw(&lx, "blockaddr");
                    const uint32_t tsym = wf_ir_parse_sym_ref(&lx, mod);
                    uint64_t bb = 0u;
                    const bool parsed = label ? wf_ir_consume_ch(&lx, 'b') && wf_ir_consume_ch(&lx, 'b') &&
                                                    wf_ir_read_u64(&lx, &bb) && bb <= UINT32_MAX
                                              : wf_ir_read_i64(&lx, &add);
                    if (lx.failed || !parsed || boff > UINT32_MAX ||
                        !wf_opt_mod_add_global_reloc(mod, sid, (uint32_t)boff, label ? BUSTER_WF_IR_SYM_NONE : tsym,
                                                     label ? (int64_t)wf_ir_aux_pack(tsym, (uint32_t)bb) : add))
                    {
                        wf_ir_lex_err(&lx, "failed to add global reloc");
                        ok = false;
                        break;
                    }
                }
            }
            else if (wf_ir_consume_kw(&lx, "fn"))
            {
                const uint32_t sid = wf_ir_parse_sym_ref(&lx, mod);
                uint32_t poff = 0u;
                uint32_t pcnt = 0u;
                bool is_var = false;
                if (lx.failed || !wf_ir_parse_sig_params(&lx, mod, &poff, &pcnt, &is_var))
                {
                    ok = false;
                    break;
                }
                wf_ir_skip_ws(&lx);
                if (lx.pos + 2u > lx.len || lx.s[lx.pos] != '-' || lx.s[lx.pos + 1u] != '>')
                {
                    wf_ir_lex_err(&lx, "expected '->' in fn header");
                    ok = false;
                    break;
                }
                lx.pos += 2u;
                const char* rw = NULL;
                uint32_t rlen = 0u;
                if (!wf_ir_read_word(&lx, &rw, &rlen))
                {
                    wf_ir_lex_err(&lx, "expected return type");
                    ok = false;
                    break;
                }
                const uint8_t rty = wf_ir_parse_type_word(rw, rlen);
                uint32_t ragg = 0u;
                if (rty == WF_IR_TY_AGG)
                {
                    uint64_t sz = 0u;
                    if (!wf_ir_read_u64(&lx, &sz))
                    {
                        wf_ir_lex_err(&lx, "expected agg return size");
                        ok = false;
                        break;
                    }
                    ragg = (uint32_t)sz;
                }
                uint32_t fn_flags = is_var ? BUSTER_WF_IR_FN_VARIADIC : 0u;
                if (rty == WF_IR_TY_AGG)
                {
                    fn_flags |= BUSTER_WF_IR_FN_RETURNS_AGG;
                    fn_flags |= wf_ir_consume_kw(&lx, "in_memory") ? BUSTER_WF_IR_FN_RETURNS_IN_MEMORY : 0u;
                }
                uint32_t loop_count = 0u;
                uint64_t isa = BUSTER_WF_ISA_MASK_X86_64;
                bool explicit_cfg_flags = false;
                if (wf_ir_consume_ch(&lx, '['))
                {
                    while (ok && !wf_ir_peek_ch(&lx, ']'))
                    {
                        const char* aw = NULL;
                        uint32_t alen = 0u;
                        const bool features = wf_ir_consume_isa(&lx, &isa);
                        if (!features && !wf_ir_read_word(&lx, &aw, &alen))
                        {
                            wf_ir_lex_err(&lx, "expected function attribute");
                            ok = false;
                            break;
                        }
                        if (features)
                        {
                            // They are in ISA.
                        }
                        else if (wf_ir_word_eq(aw, alen, "fenv"))
                        {
                            fn_flags |= BUSTER_WF_IR_FN_FENV;
                        }
                        else if (wf_ir_word_eq(aw, alen, "static"))
                        {
                            fn_flags |= BUSTER_WF_IR_FN_STATIC;
                        }
                        else if (wf_ir_word_eq(aw, alen, "acyclic"))
                        {
                            fn_flags |= BUSTER_WF_IR_FN_ACYCLIC;
                            explicit_cfg_flags = true;
                        }
                        else if (wf_ir_word_eq(aw, alen, "leaf"))
                        {
                            fn_flags |= BUSTER_WF_IR_FN_LEAF;
                            explicit_cfg_flags = true;
                        }
                        else if (wf_ir_word_eq(aw, alen, "irreducible"))
                        {
                            fn_flags |= BUSTER_WF_IR_FN_HAS_IRREDUCIBLE;
                            explicit_cfg_flags = true;
                        }
                        else if (wf_ir_word_eq(aw, alen, "loop_count"))
                        {
                            uint64_t lc = 0u;
                            if (!wf_ir_consume_ch(&lx, '=') || !wf_ir_read_u64(&lx, &lc))
                            {
                                wf_ir_lex_err(&lx, "expected loop_count=N");
                                ok = false;
                                break;
                            }
                            loop_count = (uint32_t)lc;
                            explicit_cfg_flags = true;
                        }
                        else if (wf_ir_word_eq(aw, alen, "auto"))
                        {
                            explicit_cfg_flags = false;
                        }
                        else
                        {
                            wf_ir_lex_err(&lx, "unknown function attribute");
                            ok = false;
                            break;
                        }
                        (void)wf_ir_consume_ch(&lx, ',');
                    }
                    if (ok && !wf_ir_consume_ch(&lx, ']'))
                    {
                        wf_ir_lex_err(&lx, "expected ']' after function attributes");
                        ok = false;
                        break;
                    }
                }
                if (!wf_ir_consume_ch(&lx, '{') || mod->func_count >= mod->func_cap)
                {
                    wf_ir_lex_err(&lx, "expected '{' or func overflow");
                    ok = false;
                    break;
                }
                const uint32_t fidx = mod->func_count;
                mod->func_count += 1u;
                WfOptFunc* const fn = &mod->funcs[fidx];
                memset(fn, 0, sizeof(*fn));
                fn->sym_id = sid;
                fn->ret_ty = rty;
                fn->ret_agg_size = ragg;
                fn->flags = fn_flags;
                fn->param_off = poff;
                fn->param_count = pcnt;
                fn->loop_count = loop_count;
                fn->isa = isa;
                WfOptSymbol* const s = &mod->syms[sid];
                s->kind = WF_IR_SYM_FUNC_DEF;
                s->ret_ty = rty;
                s->func_idx = fidx;
                s->param_off = poff;
                s->param_count = pcnt;
                s->is_variadic = is_var ? 1u : 0u;
                s->flags |= BUSTER_WF_IR_SYM_SIGNATURE_KNOWN;
                if ((fn_flags & BUSTER_WF_IR_FN_STATIC) != 0u)
                {
                    s->flags |= BUSTER_WF_IR_SYM_STATIC;
                }
                if (!wf_ir_parse_func_body(&lx, &pscratch, mod, fn, explicit_cfg_flags))
                {
                    ok = false;
                }
            }
            else
            {
                wf_ir_lex_err(&lx, "unexpected top-level token");
                ok = false;
            }
        }
        ok = ok && !lx.failed;
        wf_opt_ir_arena_destroy(&pscratch);
    }
    return ok;
}
