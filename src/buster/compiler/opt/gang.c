// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// K-Gang (#6126). Replace the acyclic body of a counted region by a loop of complete
// gangs and one masked copy. Use the same order and the same row plan for both copies.
// The original test guards setup and finish, so zero iterations never touch the seed.
#pragma once

#include <buster/compiler/opt/rewrite.c>

#define BUSTER_WF_GANG_NONE BUSTER_WF_IR_VAL_NONE
#define BUSTER_WF_GANG_VARY INT64_MIN
#define BUSTER_WF_GANG_PARTS 8u

typedef struct WfGangRow WfGangRow;
struct WfGangRow
{
    int64_t stride; // 0 is uniform, VARY is not affine
    uint32_t scalar;
    uint32_t vector[BUSTER_WF_GANG_PARTS];
    uint32_t combine;
    uint32_t first;
    uint32_t broadcast;
    uint32_t uses;
    uint8_t binary;
    bool address;
    bool skip;
};

typedef struct WfGangState WfGangState;
struct WfGangState
{
    const WfSpmdCarry* carry;
    uint32_t home;
    uint32_t last;
    uint32_t assigned[BUSTER_WF_GANG_PARTS];
};

typedef struct WfGangEdge WfGangEdge;
struct WfGangEdge
{
    uint32_t mask[BUSTER_WF_GANG_PARTS];
    uint32_t second[BUSTER_WF_GANG_PARTS];
};

typedef struct WfGang WfGang;
struct WfGang
{
    WfRewrite out;
    WfOptIrArena* arena;
    const WfOptFunc* src;
    WfSpmdLoop* loop;
    const char* why;
    uint32_t* map;
    uint32_t* block;
    WfGangRow* rows;
    WfGangEdge* edges;
    WfGangState* state;
    uint32_t head;
    uint32_t latch;
    uint32_t exit;
    uint32_t iv;
    uint32_t initial;
    uint32_t bound;
    uint32_t parts;
    uint32_t lanes;
    uint32_t remaining;
    uint32_t full;
    uint32_t part;
    uint32_t active;
    bool inclusive;
};

static void wf_gang_refuse(WfGang* g, const char* why)
{
    if (g->why == NULL)
    {
        g->why = why;
    }
}

static uint32_t wf_gang_emit(WfGang* g, uint8_t op, uint8_t ty, uint32_t a, uint32_t b, uint32_t c, uint64_t imm)
{
    const uint16_t flags = (wf_ir_op_traits[op] & WF_IR_TR_INT_WRAP) != 0u ? BUSTER_WF_IR_F_WRAP : 0u;
    return wf_rewrite_emit(&g->out, (WfOptInst){ op, ty, flags, a, b, c }, (WfOptInstAux){ .imm_u64 = imm });
}

static uint32_t wf_gang_op(WfGang* g, uint8_t op, uint8_t ty, uint32_t a, uint32_t b)
{
    return wf_rewrite_op(&g->out, op, ty, a, b, 0u);
}

static uint32_t wf_gang_literal(WfGang* g, uint8_t ty, uint64_t bits)
{
    return wf_rewrite_literal(&g->out, ty, bits);
}

static uint32_t wf_gang_conversion(WfGang* g, uint8_t from, uint8_t to, uint32_t x)
{
    return from == to ? x : wf_gang_op(g, from > to ? WF_IR_OP_TRUNC : WF_IR_OP_ZEXT, to, x, BUSTER_WF_GANG_NONE);
}

static uint32_t wf_gang_vec(WfGang* g, uint32_t what, uint8_t ty, uint32_t a, uint32_t b, uint32_t c, uint32_t imm)
{
    return wf_gang_emit(g, wf_ir_vec_op(what), ty, a, b, c, wf_ir_vec_pack(what, imm));
}

static uint32_t wf_gang_un(WfGang* g, uint32_t what, uint8_t ty, uint32_t a)
{
    return wf_gang_vec(g, what, ty, a, BUSTER_WF_GANG_NONE, BUSTER_WF_GANG_NONE, 0u);
}

static uint32_t wf_gang_bin(WfGang* g, uint32_t what, uint8_t ty, uint32_t a, uint32_t b)
{
    return wf_gang_vec(g, what, ty, a, b, BUSTER_WF_GANG_NONE, 0u);
}

static uint8_t wf_gang_type(uint32_t bytes)
{
    return bytes > 32u ? WF_IR_TY_V512 : bytes > 16u ? WF_IR_TY_V256 : WF_IR_TY_V128;
}

static uint32_t wf_gang_size(uint8_t ty)
{
    const uint32_t size = wf_ir_type_bytes(ty);
    return size == 0u ? 1u : size;
}

static uint32_t wf_gang_log(uint32_t bytes)
{
    return (uint32_t)__builtin_ctz(bytes);
}

static uint8_t wf_gang_vty(const WfGang* g, uint8_t ty)
{
    return wf_gang_type(g->lanes * wf_gang_size(ty));
}

static uint32_t wf_gang_mask(WfGang* g, uint32_t mask, uint8_t ty)
{
    const uint8_t from = wf_ir_mask_type(g->lanes);
    const uint8_t to = wf_ir_mask_type(wf_ir_type_bytes(wf_gang_vty(g, ty)) / wf_gang_size(ty));
    return from == to ? mask : wf_gang_un(g, WF_VEC_KSIZE, to, mask);
}

static uint32_t wf_gang_blend(WfGang* g, uint8_t ty, uint32_t a, uint32_t b, uint32_t mask)
{
    uint32_t value = b;
    if (mask != g->full && a != b)
    {
        // A short-circuit expression joins predicates. Both inputs are
        // masks, even when one edge supplies a constant false or true.
        if (ty == WF_IR_TY_I1)
        {
            const uint8_t kt = wf_ir_mask_type(g->lanes);
            const uint32_t no = wf_gang_bin(g, WF_VEC_KANDN, kt, mask, a);
            const uint32_t yes = wf_gang_bin(g, WF_VEC_KAND, kt, mask, b);
            value = wf_gang_bin(g, WF_VEC_KOR, kt, no, yes);
        }
        else
        {
            value = wf_gang_vec(g, WF_VEC_BLENDB + wf_gang_log(wf_gang_size(ty)), wf_gang_vty(g, ty), a, b, wf_gang_mask(g, mask, ty), 0u);
        }
    }
    return value;
}

static uint32_t wf_gang_constant(WfGang* g, uint8_t vt, uint32_t size, uint64_t start, uint64_t step)
{
    WfOptFunc* const fn = &g->out.fn;
    const uint32_t pool = fn->const_pool_count;
    const uint32_t pieces = step == 0u ? 1u : wf_ir_type_bytes(vt) / 16u;
    uint32_t v = 0u;
    if (pool + pieces > fn->const_pool_cap || size > 8u)
    {
        wf_gang_refuse(g, "no room for a gang constant");
    }
    else
    {
        uint8_t* const bytes = (uint8_t*)(fn->const_pool + pool);
        for (uint32_t i = 0u; i < 16u * pieces; i += size)
        {
            memcpy(bytes + i, &start, size);
            start += step;
        }
        fn->const_pool_count += pieces;
        const uint64_t imm = wf_ir_aux_pack(pool, vt == WF_IR_TY_V128 ? 0u : pieces);
        v = wf_rewrite_op(&g->out, WF_IR_OP_FCONST, vt, BUSTER_WF_GANG_NONE, BUSTER_WF_GANG_NONE, imm);
    }
    return v;
}

static uint32_t wf_gang_home(WfGang* g, uint8_t ty)
{
    WfOptFunc* const fn = &g->out.fn;
    const uint32_t h = fn->home_count;
    if (h < fn->home_cap)
    {
        fn->home_tys[h] = ty;
        fn->home_count += 1u;
    }
    else
    {
        wf_gang_refuse(g, "too many gang homes");
    }
    return h;
}

static uint32_t wf_gang_scalar(const WfGang* g, uint32_t v)
{
    const WfOptFunc* const fn = g->src;
    return v >= fn->inst_count ? g->out.fn.inst_cap + (v - fn->inst_count) :
           v < fn->blocks[g->head + 1u].inst_off ? g->map[v] : g->rows[v].scalar;
}

// Make an affine value into a vector only at a use which needs one. A contiguous
// address stays a scalar through the entire chain from the index to the memory row.
static uint32_t wf_gang_value(WfGang* g, uint32_t v)
{
    WfGangRow* const r = &g->rows[v];
    const uint32_t part = r->stride == 0 ? 0u : g->part;
    if (r->vector[part] == BUSTER_WF_GANG_NONE)
    {
        const uint8_t ty = wf_verify_val_ty(g->src, v);
        const uint32_t size = wf_gang_size(ty);
        const uint8_t vt = wf_gang_vty(g, ty);
        const uint32_t what = ty == WF_IR_TY_F32 ? WF_VEC_SPLATSS : ty == WF_IR_TY_F64 ? WF_VEC_SPLATSD : WF_VEC_SPLATB + wf_gang_log(size);
        uint32_t value = 0u;
        if (r->stride == BUSTER_WF_GANG_VARY && v < g->src->inst_count)
        {
            // Only a home can have lanes still waiting for a first assignment.
            wf_gang_refuse(g, "missing vector for a varying operand");
        }
        if (ty == WF_IR_TY_I1)
        {
            const uint8_t kt = wf_ir_mask_type(g->lanes);
            if (v < g->src->inst_count && g->src->insts[v].op == WF_IR_OP_ICONST)
            {
                value = (g->src->aux[v].imm_u64 & 1u) != 0u ? g->full : wf_gang_literal(g, kt, 0u);
            }
            else if (r->stride == 0)
            {
                const uint8_t it = WF_IR_TY_I8 + kt - WF_IR_TY_K8;
                const uint32_t bits = wf_gang_op(g, WF_IR_OP_SEXT, it, wf_gang_scalar(g, v), BUSTER_WF_GANG_NONE);
                value = wf_gang_bin(g, WF_VEC_KAND, kt, g->full, wf_gang_un(g, WF_VEC_KFROM, kt, bits));
            }
            else
            {
                value = wf_gang_literal(g, kt, 0u);
            }
        }
        else if (r->stride == BUSTER_WF_GANG_VARY)
        {
            // A lane-local home before its first assignment. Its inactive lanes have no uses.
            value = wf_gang_constant(g, vt, size, 0u, 0u);
        }
        else if (v < g->src->inst_count && (g->src->insts[v].op == WF_IR_OP_ICONST || g->src->insts[v].op == WF_IR_OP_FCONST))
        {
            value = wf_gang_constant(g, vt, size, g->src->aux[v].imm_u64, 0u);
        }
        else
        {
            uint32_t x = wf_gang_scalar(g, v);
            if (ty == WF_IR_TY_PTR)
            {
                x = wf_gang_op(g, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, x, BUSTER_WF_GANG_NONE);
            }
            value = wf_gang_un(g, what, vt, x);
            if (r->stride != 0)
            {
                const uint64_t stride = (uint64_t)r->stride;
                const uint32_t offsets = wf_gang_constant(g, vt, size, stride * part * g->lanes, stride);
                value = wf_gang_bin(g, WF_VEC_PADDB + wf_gang_log(size), vt, value, offsets);
            }
        }
        r->vector[part] = value;
    }
    return r->vector[part];
}

static bool wf_gang_integer_div(uint8_t op)
{
    return op >= WF_IR_OP_SDIV && op <= WF_IR_OP_UREM;
}

static uint32_t wf_gang_binary(uint8_t op, uint8_t ty)
{
    const uint32_t n = wf_gang_log(wf_gang_size(ty));
    const uint32_t d = ty == WF_IR_TY_F64 ? 1u : 0u;
    uint32_t what = WF_VEC_COUNT;
    switch (op)
    {
        case WF_IR_OP_ADD: what = WF_VEC_PADDB + n; break;
        case WF_IR_OP_SUB: what = WF_VEC_PSUBB + n; break;
        case WF_IR_OP_MUL: what = n == 1u ? WF_VEC_PMULLW : n == 2u ? WF_VEC_PMULLD : n == 3u ? WF_VEC_PMULLQ : WF_VEC_COUNT; break;
        case WF_IR_OP_AND: what = WF_VEC_PAND; break;
        case WF_IR_OP_OR: what = WF_VEC_POR; break;
        case WF_IR_OP_XOR: what = WF_VEC_PXOR; break;
        case WF_IR_OP_SHL: what = WF_VEC_SHLW + n - 1u; break;
        case WF_IR_OP_LSHR: what = WF_VEC_SHRW + n - 1u; break;
        case WF_IR_OP_ASHR: what = WF_VEC_SARW + n - 1u; break;
        case WF_IR_OP_FADD: what = WF_VEC_ADDPS + d; break;
        case WF_IR_OP_FSUB: what = WF_VEC_SUBPS + d; break;
        case WF_IR_OP_FMUL: what = WF_VEC_MULPS + d; break;
        case WF_IR_OP_FDIV: what = WF_VEC_DIVPS + d; break;
        default: break;
    }
    return what;
}

static uint32_t wf_gang_multiply(WfGang* g, uint8_t vt, uint32_t a, uint32_t b)
{
    const uint32_t mask = wf_gang_constant(g, vt, 2u, 255u, 0u);
    const uint32_t lo = wf_gang_bin(g, WF_VEC_PMULLW, vt, a, b);
    const uint32_t left = wf_gang_vec(g, WF_VEC_PSRLWI, vt, a, BUSTER_WF_GANG_NONE, BUSTER_WF_GANG_NONE, 8u);
    const uint32_t right = wf_gang_vec(g, WF_VEC_PSRLWI, vt, b, BUSTER_WF_GANG_NONE, BUSTER_WF_GANG_NONE, 8u);
    const uint32_t hi = wf_gang_bin(g, WF_VEC_PMULLW, vt, left, right);
    const uint32_t upper = wf_gang_vec(g, WF_VEC_PSLLWI, vt, hi, BUSTER_WF_GANG_NONE, BUSTER_WF_GANG_NONE, 8u);
    return wf_gang_bin(g, WF_VEC_POR, vt, wf_gang_bin(g, WF_VEC_PAND, vt, lo, mask), upper);
}

static uint32_t wf_gang_calc(WfGang* g, uint8_t op, uint8_t ty, uint8_t vt, uint32_t a, uint32_t b)
{
    const uint32_t what = wf_gang_binary(op, ty);
    uint32_t v = 0u;
    if (what != WF_VEC_COUNT)
    {
        v = wf_gang_bin(g, what, vt, a, b);
    }
    else if (op == WF_IR_OP_MUL && ty == WF_IR_TY_I8)
    {
        v = wf_gang_multiply(g, vt, a, b);
    }
    else
    {
        wf_gang_refuse(g, "no vector operation for a binary expression");
    }
    return v;
}

// The total division recipes of docs/wavefront-vectors.md. The plan reserves room
// for a double per lane even on the 32-bit path. Never expose a scalar idiv to a
// masked-out denominator. This pass cannot run in an FENV_ACCESS function.
static uint32_t wf_gang_divide(WfGang* g, uint8_t op, uint8_t ty, uint32_t a, uint32_t b)
{
    const bool sign = op == WF_IR_OP_SDIV || op == WF_IR_OP_SREM;
    const bool rem = op == WF_IR_OP_SREM || op == WF_IR_OP_UREM;
    const uint8_t vt = wf_gang_vty(g, ty);
    const uint8_t wide = wf_gang_vty(g, WF_IR_TY_F64);
    uint32_t q = 0u;
    if (ty == WF_IR_TY_I32)
    {
        const uint32_t to = sign ? WF_VEC_CVTI32F64 : WF_VEC_CVTU32F64;
        const uint32_t x = wf_gang_un(g, to, wide, a);
        const uint32_t y = wf_gang_un(g, to, wide, b);
        q = wf_gang_un(g, sign ? WF_VEC_CVTF64I32 : WF_VEC_CVTF64U32, vt, wf_gang_bin(g, WF_VEC_DIVPD, wide, x, y));
    }
    else if (ty == WF_IR_TY_I64)
    {
        const uint32_t zero = wf_gang_constant(g, vt, 8u, 0u, 0u);
        const uint32_t less = wf_gang_constant(g, vt, 8u, UINT64_C(0x3feffffffffffff8), 0u);
        uint32_t left = sign ? wf_gang_bin(g, WF_VEC_MAXI64, vt, a, wf_gang_bin(g, WF_VEC_PSUBQ, vt, zero, a)) : a;
        const uint32_t by = sign ? wf_gang_bin(g, WF_VEC_MAXI64, vt, b, wf_gang_bin(g, WF_VEC_PSUBQ, vt, zero, b)) : b;
        const uint32_t real = wf_gang_un(g, WF_VEC_CVTU64F64, vt, by);
        for (uint32_t round = 0u; round < 2u; round += 1u)
        {
            const uint32_t near = wf_gang_bin(g, WF_VEC_DIVPD, vt, wf_gang_un(g, WF_VEC_CVTU64F64, vt, left), real);
            const uint32_t below = wf_gang_bin(g, WF_VEC_MULPD, vt, near, less);
            const uint32_t whole = wf_gang_un(g, WF_VEC_CVTF64U64, vt, below);
            left = wf_gang_bin(g, WF_VEC_PSUBQ, vt, left, wf_gang_bin(g, WF_VEC_PMULLQ, vt, whole, by));
            q = round == 0u ? whole : wf_gang_bin(g, WF_VEC_PADDQ, vt, q, whole);
        }
        const uint32_t more = wf_gang_vec(g, WF_VEC_CMPU64, WF_IR_TY_K8, left, by, g->full, 5u);
        q = wf_gang_bin(g, WF_VEC_PSUBQ, vt, q, wf_gang_un(g, WF_VEC_LANESQ, vt, more));
        if (sign)
        {
            const uint32_t signs = wf_gang_bin(g, WF_VEC_PXOR, vt, a, b);
            const uint32_t minus = wf_gang_vec(g, WF_VEC_CMPI64, WF_IR_TY_K8, signs, zero, g->full, 1u);
            q = wf_gang_blend(g, ty, q, wf_gang_bin(g, WF_VEC_PSUBQ, vt, zero, q), minus);
        }
    }
    else
    {
        wf_gang_refuse(g, "unsupported division width");
    }
    if (rem)
    {
        const uint32_t product = wf_gang_calc(g, WF_IR_OP_MUL, ty, vt, q, b);
        q = wf_gang_calc(g, WF_IR_OP_SUB, ty, vt, a, product);
    }
    return q;
}

static uint32_t wf_gang_cast(WfGang* g, uint8_t op, uint8_t from, uint8_t ty, uint32_t x)
{
    const uint32_t a = wf_gang_log(wf_gang_size(from));
    const uint32_t b = wf_gang_log(wf_gang_size(ty));
    const uint8_t vt = wf_gang_vty(g, ty);
    uint32_t value = x;
    if (from == WF_IR_TY_I1 && ty != WF_IR_TY_I1)
    {
        value = wf_gang_un(g, WF_VEC_LANESB + b, vt, wf_gang_mask(g, x, ty));
        if (op == WF_IR_OP_ZEXT)
        {
            value = wf_gang_bin(g, WF_VEC_PSUBB + b, vt, wf_gang_constant(g, vt, 1u, 0u, 0u), value);
        }
    }
    else if (op == WF_IR_OP_TRUNC || op == WF_IR_OP_SEXT || op == WF_IR_OP_ZEXT)
    {
        const uint32_t lo = a < b ? a : b;
        const uint32_t hi = a > b ? a : b;
        const uint32_t first = op == WF_IR_OP_TRUNC ? WF_VEC_TRUNCWB : op == WF_IR_OP_SEXT ? WF_VEC_SEXTBW : WF_VEC_ZEXTBW;
        if (lo == hi || hi > 3u || ty == WF_IR_TY_I1)
        {
            wf_gang_refuse(g, "unsupported integer conversion");
        }
        else
        {
            value = wf_gang_un(g, first + (lo == 0u ? 0u : lo == 1u ? 2u : 3u) + hi - 1u, vt, x);
        }
    }
    else if (op == WF_IR_OP_FPEXT || op == WF_IR_OP_FPTRUNC)
    {
        value = wf_gang_un(g, op == WF_IR_OP_FPEXT ? WF_VEC_CVTF32F64 : WF_VEC_CVTF64F32, vt, x);
    }
    else if (op >= WF_IR_OP_SITOFP && op <= WF_IR_OP_FPTOUI && a >= 2u && b >= 2u)
    {
        const bool to_fp = op == WF_IR_OP_SITOFP || op == WF_IR_OP_UITOFP;
        const uint32_t what = to_fp ? WF_VEC_CVTI32F32 + (b - 2u) * 4u + (a - 2u) * 2u + (op == WF_IR_OP_UITOFP)
                                    : WF_VEC_CVTF32I32 + (a - 2u) * 4u + (b - 2u) * 2u + (op == WF_IR_OP_FPTOUI);
        value = wf_gang_un(g, what, vt, x);
    }
    else if (op != WF_IR_OP_BITCAST && op != WF_IR_OP_PTRTOINT && op != WF_IR_OP_INTTOPTR)
    {
        wf_gang_refuse(g, "unsupported element conversion");
    }
    return value;
}

static uint32_t wf_gang_compare(WfGang* g, uint8_t ty, bool fp, uint32_t pred, uint32_t a, uint32_t b)
{
    static const uint8_t integer[] = { 0u, 4u, 1u, 2u, 6u, 5u, 1u, 2u, 6u, 5u };
    static const uint8_t real[] = { 0u, 12u, 17u, 18u, 30u, 29u, 7u, 3u, 8u, 4u, 25u, 26u, 22u, 21u };
    const uint32_t size = wf_gang_size(ty);
    const uint8_t mask = wf_ir_mask_type(wf_ir_type_bytes(wf_gang_vty(g, ty)) / size);
    const uint32_t what = fp ? (size == 4u ? WF_VEC_CMPF32 : WF_VEC_CMPF64)
                             : (pred >= WF_IR_ICMP_ULT ? WF_VEC_CMPU8 : WF_VEC_CMPI8) + wf_gang_log(size);
    const uint32_t value = wf_gang_vec(g, what, mask, a, b, wf_gang_mask(g, g->active, ty), fp ? real[pred] : integer[pred]);
    return mask == wf_ir_mask_type(g->lanes) ? value : wf_gang_un(g, WF_VEC_KSIZE, wf_ir_mask_type(g->lanes), value);
}

static uint32_t wf_gang_low(WfGang* g, uint8_t ty, uint8_t vt, uint32_t v);

static uint32_t wf_gang_memory(WfGang* g, const WfOptInst* ins)
{
    const uint32_t none = BUSTER_WF_GANG_NONE;
    const uint32_t ptr = ins->op0;
    const bool write = ins->op == WF_IR_OP_STORE;
    const uint8_t ty = write ? wf_verify_val_ty(g->src, ins->op1) : ins->ty;
    const uint8_t vt = wf_gang_vty(g, ty);
    const uint8_t result = write ? WF_IR_TY_VOID : vt;
    const uint32_t size = wf_gang_size(ty);
    const uint32_t data = write ? wf_gang_value(g, ins->op1) : none;
    const int64_t stride = g->rows[ptr].stride;
    uint32_t value = 0u;
    if (stride == (int64_t)size)
    {
        uint32_t addr = wf_gang_scalar(g, ptr);
        if (g->part != 0u)
        {
            // A private address lets B2 fold base + scale * index + displacement.
            if (ptr < g->src->inst_count && g->src->insts[ptr].op == WF_IR_OP_PTRADD)
            {
                const WfOptInst add = g->src->insts[ptr];
                uint32_t index = wf_gang_scalar(g, add.op1);
                if (add.op1 < g->src->inst_count && g->src->insts[add.op1].op == WF_IR_OP_SHL)
                {
                    const WfOptInst shift = g->src->insts[add.op1];
                    index = wf_gang_op(g, WF_IR_OP_SHL, WF_IR_TY_I64, wf_gang_scalar(g, shift.op0), wf_gang_scalar(g, shift.op1));
                }
                addr = wf_gang_op(g, WF_IR_OP_PTRADD, WF_IR_TY_PTR, wf_gang_scalar(g, add.op0), index);
            }
            const uint32_t off = wf_gang_literal(g, WF_IR_TY_I64, g->part * g->lanes * size);
            addr = wf_gang_op(g, WF_IR_OP_PTRADD, WF_IR_TY_PTR, addr, off);
        }
        if (g->active == g->full && size * g->lanes == wf_ir_type_bytes(vt))
        {
            value = wf_rewrite_emit(&g->out, (WfOptInst){ ins->op, result, 0u, addr, data, none },
                                    (WfOptInstAux){ .meta = wf_ir_meta_pack(1u, 0u) });
        }
        else
        {
            const uint32_t mask = wf_gang_mask(g, g->active, ty);
            const uint32_t what = (write ? WF_VEC_STOREB : WF_VEC_LOADB) + wf_gang_log(size);
            value = wf_gang_vec(g, what, result, addr, write ? data : mask, write ? mask : none, 0u);
        }
    }
    else if (!write && stride == 0)
    {
        // Uniform address. Touch just its first element, and only if a lane
        // got here. A scalar load on an empty arm could fault.
        const uint8_t kt = wf_ir_mask_type(g->lanes);
        const uint8_t it = WF_IR_TY_I8 + kt - WF_IR_TY_K8;
        const uint32_t bits = wf_gang_un(g, WF_VEC_KTO, it, g->active);
        const uint32_t any = wf_rewrite_op(&g->out, WF_IR_OP_ICMP, WF_IR_TY_I1, bits, wf_gang_literal(g, it, 0u), WF_IR_ICMP_NE);
        const uint32_t one = wf_gang_un(g, WF_VEC_KFROM, kt, wf_gang_conversion(g, WF_IR_TY_I1, it, any));
        const uint32_t x = wf_gang_vec(g, WF_VEC_LOADB + wf_gang_log(size), vt, wf_gang_scalar(g, ptr), wf_gang_mask(g, one, ty), none, 0u);
        const uint32_t what = ty == WF_IR_TY_F32 ? WF_VEC_SPLATSS : ty == WF_IR_TY_F64 ? WF_VEC_SPLATSD : WF_VEC_SPLATB + wf_gang_log(size);
        value = wf_gang_un(g, what, vt, wf_gang_low(g, ty == WF_IR_TY_PTR ? WF_IR_TY_I64 : ty, vt, x));
    }
    else if (g->loop->strict)
    {
        wf_gang_refuse(g, write ? "_Strict forbids a scatter" : "_Strict forbids a gather");
    }
    else if (size >= 4u && g->lanes <= 8u && ptr < g->src->inst_count && g->src->insts[ptr].op == WF_IR_OP_PTRADD &&
             g->rows[g->src->insts[ptr].op0].stride == 0)
    {
        const WfOptInst* const add = &g->src->insts[ptr];
        const uint32_t base = wf_gang_scalar(g, add->op0);
        const uint32_t index = wf_gang_value(g, add->op1);
        const uint32_t what = (write ? WF_VEC_SCATTERQD : WF_VEC_GATHERQD) + (size == 8u);
        if (write)
        {
            wf_gang_op(g, WF_IR_OP_VEC_MASK, WF_IR_TY_VOID, g->active, none);
        }
        value = wf_gang_vec(g, what, result, base, index, write ? data : g->active, 0u);
    }
    else
    {
        wf_gang_refuse(g, "unsupported indexed memory access");
    }
    return value;
}

static uint32_t wf_gang_end(const WfOptFunc* fn, uint32_t b)
{
    return fn->blocks[b].inst_off + fn->blocks[b].inst_count - 1u;
}

// B1 emits straight-line arms in source order. The step is their sole join on
// continue. Check the edges before using the interval as a topological order.
static void wf_gang_order(WfGang* g)
{
    const WfOptFunc* const fn = g->src;
    const WfOptInst* const term = &fn->insts[wf_gang_end(fn, g->head)];
    g->exit = term->op2;
    g->latch = g->exit - 1u;
    g->iv = fn->inst_count + g->loop->iv;
    if (term->op != WF_IR_OP_COND_BR || term->op1 != g->head + 1u || g->exit <= g->head + 2u ||
        g->exit >= fn->block_count || g->loop->iv >= fn->home_count || term->op0 >= fn->inst_count ||
        fn->insts[term->op0].op != WF_IR_OP_ICMP || fn->blocks[g->head].hw_count != 0u ||
        fn->blocks[g->head].phi_count != 0u || fn->blocks[g->exit].phi_count != 0u)
    {
        wf_gang_refuse(g, "the loop needs a counted header");
    }
    else
    {
        const WfOptInst* const cmp = &fn->insts[term->op0];
        const uint32_t pred = wf_ir_aux_lo(fn->aux[term->op0].imm_u64);
        g->inclusive = (pred & 1u) != 0u;
        const uint32_t x = cmp->op0;
        const bool left = x == g->iv || (x < fn->inst_count && fn->insts[x].op0 == g->iv &&
                                          (fn->insts[x].op == WF_IR_OP_SEXT || fn->insts[x].op == WF_IR_OP_ZEXT));
        g->bound = left ? cmp->op1 : cmp->op0;
        g->initial = left ? cmp->op0 : cmp->op1;
        const uint8_t ty = wf_verify_val_ty(fn, g->initial);
        const uint32_t v = g->initial;
        const bool promoted = v < fn->inst_count && fn->insts[v].op0 == g->iv &&
                              (fn->insts[v].op == WF_IR_OP_SEXT || fn->insts[v].op == WF_IR_OP_ZEXT);
        if ((v != g->iv && !promoted) || (ty != WF_IR_TY_I32 && ty != WF_IR_TY_I64) || pred < WF_IR_ICMP_SLT)
        {
            wf_gang_refuse(g, "unsupported index or bound conversion");
        }
        for (uint32_t b = g->head + 1u; b < g->exit && g->why == NULL; b += 1u)
        {
            const WfOptBlock* const bb = &fn->blocks[b];
            const uint8_t op = fn->insts[wf_gang_end(fn, b)].op;
            for (uint32_t j = 0u; j < bb->phi_count; j += 1u)
            {
                if (fn->insts[bb->inst_off + j].op != WF_IR_OP_PHI2)
                {
                    wf_gang_refuse(g, "only two-way joins inside the region");
                }
            }
            if (op != WF_IR_OP_BR && op != WF_IR_OP_COND_BR)
            {
                wf_gang_refuse(g, "unsupported region exit");
            }
            for (uint32_t s = 0u; s < bb->succ_count; s += 1u)
            {
                const uint32_t dst = fn->succs[bb->succ_off + s];
                if (b == g->latch ? dst != g->head : dst <= b || dst > g->latch)
                {
                    wf_gang_refuse(g, "inner loop or non-forward edge");
                }
            }
            for (uint32_t p = 0u; p < bb->pred_count; p += 1u)
            {
                const uint32_t pred_bb = fn->preds[bb->pred_off + p];
                if (pred_bb < g->head || pred_bb >= b)
                {
                    wf_gang_refuse(g, "region has another entry");
                }
            }
            for (uint32_t j = 0u; j < bb->hw_count; j += 1u)
            {
                const WfOptHomeWrite w = fn->home_writes[bb->hw_off + j];
                const uint32_t h = w.home;
                // A home write consumes the original result, even if its only
                // instruction use can fold it away (e.g. a multiply-add).
                g->rows[w.val].uses += 1u;
                g->rows[fn->inst_count + h].stride = BUSTER_WF_GANG_VARY;
                if ((h == g->loop->iv) != (b == g->latch))
                {
                    wf_gang_refuse(g, "unsupported index update");
                }
            }
        }
        g->rows[g->iv].stride = g->loop->step;
    }
}

static int64_t wf_gang_stride(const WfGang* g, const WfOptInst* ins)
{
    const uint8_t op = ins->op;
    const int64_t vary = BUSTER_WF_GANG_VARY;
    int64_t stride = vary;
    if (op == WF_IR_OP_ICONST || op == WF_IR_OP_FCONST || op == WF_IR_OP_SYMADDR)
    {
        stride = 0;
    }
    else if (op == WF_IR_OP_BITCAST)
    {
        stride = g->rows[ins->op0].stride;
    }
    else if (op == WF_IR_OP_ZEXT || op == WF_IR_OP_SEXT)
    {
        // Addition is affine modulo the old width. An extension across its
        // wrap is not. Only the index itself has a no-overflow promise, and
        // only in the signedness declared for it. Keep promotions of a
        // narrower index through int when it fits the extension as well.
        const uint32_t v = ins->op0;
        const bool zero = op == WF_IR_OP_ZEXT;
        const bool direct = v == g->iv && zero == g->loop->unsigned_index;
        const bool promoted = v < g->src->inst_count && g->src->insts[v].op0 == g->iv &&
                              ((g->src->insts[v].op == WF_IR_OP_SEXT && !zero) || g->src->insts[v].op == WF_IR_OP_ZEXT);
        if (direct || promoted || g->rows[v].stride == 0)
        {
            stride = g->rows[v].stride;
        }
    }
    else if (op == WF_IR_OP_ADD || op == WF_IR_OP_SUB || op == WF_IR_OP_PTRADD || op == WF_IR_OP_SHL || op == WF_IR_OP_MUL)
    {
        const int64_t a = g->rows[ins->op0].stride;
        const int64_t b = g->rows[ins->op1].stride;
        if (a != vary && b != vary)
        {
            if (op == WF_IR_OP_SHL || op == WF_IR_OP_MUL)
            {
                if (ins->op1 < g->src->inst_count && g->src->insts[ins->op1].op == WF_IR_OP_ICONST)
                {
                    const uint64_t k = g->src->aux[ins->op1].imm_u64;
                    stride = (int64_t)((uint64_t)a * (op == WF_IR_OP_SHL ? UINT64_C(1) << (k & 63u) : k));
                }
            }
            else
            {
                stride = (int64_t)(op == WF_IR_OP_SUB ? (uint64_t)a - (uint64_t)b : (uint64_t)a + (uint64_t)b);
            }
        }
    }
    return stride;
}

// A reload in an arm is equivalent only if the original load is in the
// predecessor after its last possible clobber. The arms are read-only.
// Apply the same test to a load used in computing the address itself.
static bool wf_gang_same(const WfOptFunc* fn, uint32_t a, uint32_t b, uint32_t reload)
{
    while (a != b && b < fn->inst_count)
    {
        const WfOptInst y = fn->insts[b];
        if (y.op == WF_IR_OP_BITCAST && wf_verify_val_ty(fn, y.op0) == y.ty)
        {
            b = y.op0;
        }
        else if (a < fn->inst_count && fn->insts[a].op == y.op && fn->insts[a].ty == y.ty)
        {
            const WfOptInst x = fn->insts[a];
            if (y.op == WF_IR_OP_PTRADD && x.op0 == y.op0)
            {
                a = x.op1;
                b = y.op1;
            }
            else if ((y.op == WF_IR_OP_LOAD && a >= reload) || y.op == WF_IR_OP_ZEXT || y.op == WF_IR_OP_SEXT ||
                     (y.op == WF_IR_OP_SHL && x.op1 < fn->inst_count && y.op1 < fn->inst_count &&
                      fn->insts[x.op1].op == WF_IR_OP_ICONST && fn->insts[y.op1].op == WF_IR_OP_ICONST &&
                      fn->aux[x.op1].imm_u64 == fn->aux[y.op1].imm_u64))
            {
                a = x.op0;
                b = y.op0;
            }
            else
            {
                break;
            }
        }
        else
        {
            break;
        }
    }
    return a == b;
}

static void wf_gang_minmax(WfGang* g, uint32_t b)
{
    const WfOptFunc* const fn = g->src;
    const WfOptBlock* const bb = fn->blocks;
    const uint32_t i = wf_gang_end(fn, b);
    const WfOptInst br = fn->insts[i];
    const uint32_t join = b + 3u;
    const uint32_t j = bb[join].inst_off;
    const WfOptInst phi = fn->insts[j];
    bool ok = br.op == WF_IR_OP_COND_BR && br.op1 == b + 1u && br.op2 == b + 2u && br.op0 == i - 1u &&
              fn->insts[i - 1u].op == WF_IR_OP_ICMP && g->rows[i - 1u].uses == 1u && bb[b].hw_count == 0u &&
              phi.op == WF_IR_OP_PHI2 && bb[join].phi_count == 1u && bb[join].pred_count == 2u;
    for (uint32_t arm = b + 1u; ok && arm < join; arm += 1u)
    {
        ok = bb[arm].pred_count == 1u && bb[arm].hw_count == 0u && bb[arm].succ_count == 1u &&
             fn->succs[bb[arm].succ_off] == join;
        for (uint32_t k = bb[arm].inst_off; ok && k < wf_gang_end(fn, arm); k += 1u)
        {
            const uint8_t op = fn->insts[k].op;
            ok = op == WF_IR_OP_BITCAST || op == WF_IR_OP_ICONST || op == WF_IR_OP_PTRADD || op == WF_IR_OP_SHL ||
                 op == WF_IR_OP_LOAD || op == WF_IR_OP_SEXT || op == WF_IR_OP_ZEXT;
        }
    }
    if (ok)
    {
        const WfOptInst cmp = fn->insts[i - 1u];
        const uint32_t pred = wf_ir_aux_lo(fn->aux[i - 1u].imm_u64);
        uint32_t reload = i - 1u;
        while (reload > bb[b].inst_off &&
               (wf_ir_op_traits[fn->insts[reload - 1u].op] & (WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER)) == 0u)
        {
            reload -= 1u;
        }
        const bool same = wf_gang_same(fn, cmp.op0, phi.op0, reload) && wf_gang_same(fn, cmp.op1, phi.op1, reload);
        const bool reverse = wf_gang_same(fn, cmp.op0, phi.op1, reload) && wf_gang_same(fn, cmp.op1, phi.op0, reload);
        if (pred >= WF_IR_ICMP_SLT && (same || reverse) && wf_verify_val_ty(fn, cmp.op0) == phi.ty)
        {
            const bool greater = pred == WF_IR_ICMP_SGT || pred == WF_IR_ICMP_SGE || pred == WF_IR_ICMP_UGT || pred == WF_IR_ICMP_UGE;
            const uint32_t base = greater == same ? WF_VEC_MAXI8 : WF_VEC_MINI8;
            g->rows[j].combine = i - 1u;
            g->rows[j].first = base + (pred >= WF_IR_ICMP_ULT ? 4u : 0u) + wf_gang_log(wf_gang_size(phi.ty));
            g->rows[i - 1u].skip = true;
            g->rows[i].combine = join;
        }
    }
}

static void wf_gang_combine(WfGang* g, uint32_t first, uint32_t end)
{
    const WfOptFunc* const fn = g->src;
    for (uint32_t b = g->head + 1u; b + 3u < g->latch; b += 1u)
    {
        wf_gang_minmax(g, b);
    }
    for (uint32_t i = first; i < end; i += 1u)
    {
        const WfOptInst ins = fn->insts[i];
        if ((ins.op == WF_IR_OP_FADD || ins.op == WF_IR_OP_FSUB) &&
            (ins.flags & BUSTER_WF_IR_F_FP_CONTRACT_MASK) != BUSTER_WF_IR_F_FP_CONTRACT_OFF)
        {
            for (uint32_t s = 0u; s < 2u && g->rows[i].combine == 0u; s += 1u)
            {
                const uint32_t mul = s == 0u ? ins.op0 : ins.op1;
                if (mul >= first && mul < i && fn->insts[mul].op == WF_IR_OP_FMUL && g->rows[mul].uses == 1u &&
                    ((fn->aux[mul].meta != 0u && fn->aux[mul].meta == fn->aux[i].meta) ||
                     (ins.flags & BUSTER_WF_IR_F_FP_CONTRACT_MASK) == BUSTER_WF_IR_F_FP_CONTRACT_FAST))
                {
                    g->rows[mul].skip = true;
                    g->rows[i].combine = mul;
                    const uint32_t base = ins.op == WF_IR_OP_FADD ? WF_VEC_MADDF32 : s == 0u ? WF_VEC_MSUBF32 : WF_VEC_NMADDF32;
                    g->rows[i].first = base + (ins.ty == WF_IR_TY_F64);
                }
            }
        }
    }
}


// Shapes of 16 source rows. Only the arithmetic that can carry a stride needs
// its predecessors. The other shapes depend solely on opcode. Keep a compact
// list of loads and stores for the reverse walk of their address trees.
static uint32_t wf_gang_shapes(WfGang* g, uint32_t first, uint32_t end, uint32_t widest)
{
    enum
    {
        WF_GANG_UNIFORM = 1u,
        WF_GANG_AFFINE = 2u,
        WF_GANG_ACCESS = 4u,
        WF_GANG_DIVIDE = 8u,
        WF_GANG_ATOMIC = 16u,
    };
    static const _Alignas(64) uint8_t kinds[128] = {
        [WF_IR_OP_ICONST] = WF_GANG_UNIFORM, [WF_IR_OP_FCONST] = WF_GANG_UNIFORM, [WF_IR_OP_SYMADDR] = WF_GANG_UNIFORM,
        [WF_IR_OP_ZEXT] = WF_GANG_AFFINE, [WF_IR_OP_SEXT] = WF_GANG_AFFINE, [WF_IR_OP_BITCAST] = WF_GANG_AFFINE,
        [WF_IR_OP_ADD] = WF_GANG_AFFINE, [WF_IR_OP_SUB] = WF_GANG_AFFINE, [WF_IR_OP_PTRADD] = WF_GANG_AFFINE,
        [WF_IR_OP_SHL] = WF_GANG_AFFINE, [WF_IR_OP_MUL] = WF_GANG_AFFINE,
        [WF_IR_OP_LOAD] = WF_GANG_ACCESS, [WF_IR_OP_STORE] = WF_GANG_ACCESS,
        [WF_IR_OP_SDIV] = WF_GANG_DIVIDE, [WF_IR_OP_UDIV] = WF_GANG_DIVIDE, [WF_IR_OP_SREM] = WF_GANG_DIVIDE, [WF_IR_OP_UREM] = WF_GANG_DIVIDE,
        [WF_IR_OP_ATOMIC_LOAD] = WF_GANG_ATOMIC, [WF_IR_OP_ATOMIC_STORE] = WF_GANG_ATOMIC, [WF_IR_OP_FENCE] = WF_GANG_ATOMIC,
        [WF_IR_OP_ATOMIC_CAS] = WF_GANG_ATOMIC, [WF_IR_OP_ATOMIC_RMW] = WF_GANG_ATOMIC,
    };
    const WfOptFunc* const fn = g->src;
    for (uint32_t i = first; i < end; i += 16u)
    {
        const uint32_t n = end - i < 16u ? end - i : 16u;
        const uint32_t live = (1u << n) - 1u;
        const __m512i heads = wf_ir_heads16(fn, i);
        const __m512i codes = _mm512_castsi128_si512(_mm512_cvtepi32_epi8(heads));
        const __m128i how = _mm512_castsi512_si128(_mm512_permutex2var_epi8(_mm512_load_si512(kinds), codes, _mm512_load_si512(kinds + 64u)));
        const uint32_t uniform = (uint32_t)_mm_test_epi8_mask(how, _mm_set1_epi8(WF_GANG_UNIFORM));
        uint32_t dependent = (uint32_t)_mm_test_epi8_mask(how, _mm_set1_epi8(WF_GANG_AFFINE)) & live;
        uint32_t accesses = (uint32_t)_mm_test_epi8_mask(how, _mm_set1_epi8(WF_GANG_ACCESS)) & live;
        const uint32_t atomic = (uint32_t)_mm_test_epi8_mask(how, _mm_set1_epi8(WF_GANG_ATOMIC));
        const uint32_t vol = (uint32_t)_mm512_test_epi32_mask(heads, _mm512_set1_epi32(BUSTER_WF_IR_F_VOLATILE << 16));
        if (((atomic | vol) & live) != 0u)
        {
            wf_gang_refuse(g, "volatile or atomic access");
        }
        if (((uint32_t)_mm_test_epi8_mask(how, _mm_set1_epi8(WF_GANG_DIVIDE)) & live) != 0u)
        {
            widest = 8u;
        }
        for (uint32_t j = 0u; j < n; j += 1u)
        {
            const WfOptInst ins = fn->insts[i + j];
            const uint32_t count = ins.op == WF_IR_OP_PHI2 ? 2u : wf_ir_op_operand_count_tbl[ins.op];
            if (count >= 1u)
            {
                g->rows[ins.op0].uses += 1u;
            }
            if (count >= 2u)
            {
                g->rows[ins.op1].uses += 1u;
            }
            if (count >= 3u)
            {
                g->rows[ins.op2].uses += 1u;
            }
            g->rows[i + j].stride = ((uniform >> j) & 1u) != 0u ? 0 : BUSTER_WF_GANG_VARY;
        }
        while (dependent != 0u)
        {
            const uint32_t row = i + (uint32_t)__builtin_ctz(dependent);
            dependent &= dependent - 1u;
            g->rows[row].stride = wf_gang_stride(g, &fn->insts[row]);
        }
        while (accesses != 0u)
        {
            const WfOptInst ins = fn->insts[i + (uint32_t)__builtin_ctz(accesses)];
            accesses &= accesses - 1u;
            const uint8_t ty = ins.op == WF_IR_OP_LOAD ? ins.ty : wf_verify_val_ty(fn, ins.op1);
            const uint32_t size = wf_gang_size(ty);
            const int64_t stride = g->rows[ins.op0].stride;
            g->rows[ins.op0].address = true;
            const uint32_t needed = stride == (int64_t)size ? size : 8u;
            widest = widest > needed ? widest : needed;
        }
    }
    return widest;
}


static void wf_gang_plan(WfGang* g, uint32_t request)
{
    const WfOptFunc* const fn = g->src;
    const uint32_t first = fn->blocks[g->head + 1u].inst_off;
    const uint32_t end = fn->blocks[g->latch].inst_off;
    uint32_t widest = 1u;
    bool reduction = false;
    for (const WfSpmdCarry* c = g->loop->carries; c != NULL; c = c->next)
    {
        if (c->home < fn->home_count)
        {
            const uint32_t size = wf_gang_size(fn->home_tys[c->home]);
            widest = widest > size ? widest : size;
            g->state[c->home].carry = c;
            reduction = reduction || c->op != WF_TOK_ASSIGN;
        }
    }
    widest = wf_gang_shapes(g, first, end, widest);
    for (uint32_t i = end; i > first;)
    {
        i -= 1u;
        const WfOptInst* const ins = &fn->insts[i];
        if (g->rows[i].address && g->rows[i].stride != BUSTER_WF_GANG_VARY)
        {
            if (wf_ir_op_operand_count_tbl[ins->op] >= 1u)
            {
                g->rows[ins->op0].address = true;
            }
            if (wf_ir_op_operand_count_tbl[ins->op] >= 2u)
            {
                g->rows[ins->op1].address = true;
            }
        }
        else if (ins->op != WF_IR_OP_ICONST && ins->op != WF_IR_OP_STORE && ins->op != WF_IR_OP_LOAD)
        {
            const uint32_t size = wf_gang_size(ins->ty);
            widest = widest > size ? widest : size;
            if (wf_ir_op_operand_count_tbl[ins->op] >= 1u)
            {
                const uint32_t input = wf_gang_size(wf_verify_val_ty(fn, ins->op0));
                widest = widest > input ? widest : input;
            }
        }
    }
    wf_gang_combine(g, first, end);
    if (widest > 8u)
    {
        wf_gang_refuse(g, "element wider than 64 bits");
        widest = 8u;
    }
    const uint32_t capacity = 64u / widest;
    const uint32_t preferred = capacity * (reduction ? 4u : 2u);
    const uint32_t width = g->loop->width != 0u ? g->loop->width : request != 0u ? request : preferred > 64u ? 64u : preferred;
    g->loop->lanes = width;
    g->lanes = width < capacity ? width : capacity;
    g->parts = width / g->lanes;
    for (uint32_t i = first; i < end; i += 1u)
    {
        WfGangRow* const r = &g->rows[i];
        if (!r->skip && r->combine == 0u && r->stride == BUSTER_WF_GANG_VARY && fn->insts[i].ty != WF_IR_TY_I1)
        {
            const uint32_t what = wf_gang_binary(fn->insts[i].op, fn->insts[i].ty);
            r->binary = what == WF_VEC_COUNT ? 0u : (uint8_t)what;
        }
    }
}

static uint32_t wf_gang_reduce_op(uint8_t token, uint8_t ty)
{
    const bool fp = ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
    return token == WF_TOK_AND_ASSIGN ? WF_IR_OP_AND : token == WF_TOK_OR_ASSIGN ? WF_IR_OP_OR :
           token == WF_TOK_XOR_ASSIGN ? WF_IR_OP_XOR : token == WF_TOK_MUL_ASSIGN ? (fp ? WF_IR_OP_FMUL : WF_IR_OP_MUL) :
           fp ? WF_IR_OP_FADD : WF_IR_OP_ADD;
}

static uint32_t wf_gang_low(WfGang* g, uint8_t ty, uint8_t vt, uint32_t v)
{
    while (vt > WF_IR_TY_V128)
    {
        vt -= 1u;
        v = wf_gang_un(g, WF_VEC_HALF, vt, v);
    }
    const bool fp = ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
    const uint8_t word = ty < WF_IR_TY_I32 ? WF_IR_TY_I32 : ty == WF_IR_TY_PTR ? WF_IR_TY_I64 : ty;
    const uint32_t x = wf_gang_un(g, fp ? WF_VEC_TO_FP : WF_VEC_TO_INT, word, v);
    return ty == WF_IR_TY_PTR ? wf_gang_op(g, WF_IR_OP_INTTOPTR, ty, x, BUSTER_WF_GANG_NONE) : wf_gang_conversion(g, word, ty, x);
}

static void wf_gang_initialize(WfGang* g)
{
    const WfOptFunc* const fn = g->src;
    for (uint32_t h = 0u; h < fn->home_count; h += 1u)
    {
        WfGangState* const state = &g->state[h];
        if (state->carry != NULL && state->carry->op != WF_TOK_ASSIGN)
        {
            const uint8_t token = state->carry->op;
            const uint8_t ty = fn->home_tys[h];
            const uint8_t vt = wf_gang_vty(g, ty);
            const bool product = token == WF_TOK_MUL_ASSIGN;
            const uint64_t init = ty == WF_IR_TY_F32 ? (product ? UINT32_C(0x3f800000) : UINT32_C(0x80000000)) :
                                  ty == WF_IR_TY_F64 ? (product ? UINT64_C(0x3ff0000000000000) : UINT64_C(0x8000000000000000)) :
                                  token == WF_TOK_AND_ASSIGN ? UINT64_MAX : product ? 1u : 0u;
            const uint32_t seed = wf_gang_constant(g, vt, wf_gang_size(ty), init, 0u);
            state->home = g->out.fn.home_count;
            for (uint32_t p = 0u; p < g->parts; p += 1u)
            {
                wf_rewrite_write(&g->out, wf_gang_home(g, vt), seed);
            }
        }
    }
}

// Combine halves across registers first and within each register afterwards.
// Only after the last pair do we combine with the scalar seed.
static void wf_gang_finish(WfGang* g)
{
    for (uint32_t h = 0u; h < g->src->home_count; h += 1u)
    {
        const WfGangState* const state = &g->state[h];
        if (state->carry != NULL && state->carry->op != WF_TOK_ASSIGN)
        {
            const uint8_t ty = g->src->home_tys[h];
            const uint8_t op = wf_gang_reduce_op(state->carry->op, ty);
            uint8_t vt = wf_gang_vty(g, ty);
            uint32_t part[BUSTER_WF_GANG_PARTS];
            for (uint32_t p = 0u; p < g->parts; p += 1u)
            {
                part[p] = g->out.fn.inst_cap + state->home + p;
            }
            for (uint32_t step = g->parts / 2u; step != 0u; step /= 2u)
            {
                for (uint32_t p = 0u; p < step; p += 1u)
                {
                    part[p] = wf_gang_calc(g, op, ty, vt, part[p], part[p + step]);
                }
            }
            uint32_t low = part[0];
            for (uint32_t step = g->lanes / 2u; step != 0u; step /= 2u)
            {
                uint32_t high = 0u;
                const uint32_t offset = step * wf_gang_size(ty);
                if (offset >= 16u)
                {
                    vt -= 1u;
                    high = wf_gang_vec(g, WF_VEC_HALF, vt, low, BUSTER_WF_GANG_NONE, BUSTER_WF_GANG_NONE, 1u);
                    low = wf_gang_un(g, WF_VEC_HALF, vt, low);
                }
                else if (offset >= 4u)
                {
                    high = wf_gang_vec(g, WF_VEC_PSHUFD, vt, low, BUSTER_WF_GANG_NONE, BUSTER_WF_GANG_NONE, offset == 8u ? 0xeeu : 0x55u);
                }
                else
                {
                    high = wf_gang_vec(g, WF_VEC_PSRLDI, vt, low, BUSTER_WF_GANG_NONE, BUSTER_WF_GANG_NONE, offset * 8u);
                }
                low = wf_gang_calc(g, op, ty, vt, low, high);
            }
            const uint32_t lane = wf_gang_low(g, ty, vt, low);
            const uint32_t x = wf_gang_op(g, op, ty, g->out.fn.inst_cap + h, lane);
            wf_rewrite_write(&g->out, h, x);
        }
    }
}

// The highest set bit chooses the last writer, including when a later statement
// wrote only lower lanes. Force bit zero for bsr and discard the result on empty.
static uint32_t wf_gang_last(WfGang* g, uint8_t ty, uint32_t prev, uint32_t data, uint32_t mask)
{
    const uint32_t size = wf_gang_size(ty);
    const uint8_t vt = wf_gang_vty(g, ty);
    const uint8_t kt = wf_ir_mask_type(g->lanes);
    const uint8_t it = WF_IR_TY_I8 + kt - WF_IR_TY_K8;
    const uint8_t wt = it == WF_IR_TY_I64 ? it : WF_IR_TY_I32;
    const uint32_t bits = wf_gang_conversion(g, it, wt, wf_gang_un(g, WF_VEC_KTO, it, mask));
    const uint32_t some = wf_rewrite_op(&g->out, WF_IR_OP_ICMP, WF_IR_TY_I1, bits, wf_gang_literal(g, wt, 0u), WF_IR_ICMP_NE);
    const uint32_t safe = wf_gang_op(g, WF_IR_OP_OR, wt, bits, wf_gang_literal(g, wt, 1u));
    const uint32_t top = wf_rewrite_op(&g->out, WF_IR_OP_X86_UN, wt, safe, BUSTER_WF_GANG_NONE, WF_X86_BSR);
    const uint32_t i = wf_gang_conversion(g, wt, WF_IR_TY_I32, top);
    const uint32_t word = size < 4u ? wf_gang_op(g, WF_IR_OP_LSHR, WF_IR_TY_I32, i, wf_gang_literal(g, WF_IR_TY_I32, size == 1u ? 2u : 1u)) : i;
    const uint32_t idx = size == 8u ? wf_gang_un(g, WF_VEC_SPLATQ, vt, wf_gang_conversion(g, WF_IR_TY_I32, WF_IR_TY_I64, i)) :
                                     wf_gang_un(g, WF_VEC_SPLATD, vt, word);
    uint32_t value = 0u;
    if (vt == WF_IR_TY_V128)
    {
        // vpermd needs at least 256 bits. Widen by copying, including on a four-lane gang.
        const uint32_t wide = wf_gang_bin(g, WF_VEC_JOIN, WF_IR_TY_V256, data, data);
        const uint32_t indexes = wf_gang_bin(g, WF_VEC_JOIN, WF_IR_TY_V256, idx, idx);
        value = wf_gang_bin(g, WF_VEC_PERMD, WF_IR_TY_V256, indexes, wide);
    }
    else
    {
        value = wf_gang_bin(g, size == 8u ? WF_VEC_PERMQ : WF_VEC_PERMD, vt, idx, data);
    }
    uint32_t low = wf_gang_low(g, size < 4u ? WF_IR_TY_I32 : ty, vt == WF_IR_TY_V128 ? WF_IR_TY_V256 : vt, value);
    if (size < 4u)
    {
        const uint32_t offset = wf_gang_op(g, WF_IR_OP_AND, WF_IR_TY_I32, i, wf_gang_literal(g, WF_IR_TY_I32, 4u / size - 1u));
        const uint32_t shift = wf_gang_op(g, WF_IR_OP_SHL, WF_IR_TY_I32, offset, wf_gang_literal(g, WF_IR_TY_I32, size == 1u ? 3u : 4u));
        low = wf_gang_conversion(g, WF_IR_TY_I32, ty, wf_gang_op(g, WF_IR_OP_LSHR, WF_IR_TY_I32, low, shift));
    }
    return wf_gang_emit(g, WF_IR_OP_SELECT, ty, some, low, prev, 0u);
}

static uint32_t wf_gang_row(WfGang* g, uint32_t i, uint32_t b)
{
    const WfOptFunc* const fn = g->src;
    const WfOptInst* const ins = &fn->insts[i];
    const uint8_t op = ins->op;
    const uint8_t ty = ins->ty;
    const uint8_t vt = wf_gang_vty(g, ty);
    const uint8_t from = wf_verify_val_ty(fn, ins->op0);
    uint32_t value = 0u;
    if (g->rows[i].combine != 0u)
    {
        const uint32_t other = g->rows[i].combine;
        const WfOptInst prev = fn->insts[other];
        const uint32_t x = wf_gang_value(g, prev.op0);
        const uint32_t y = wf_gang_value(g, prev.op1);
        const uint32_t z = op == WF_IR_OP_PHI2 ? BUSTER_WF_GANG_NONE : wf_gang_value(g, ins->op0 == other ? ins->op1 : ins->op0);
        value = wf_gang_vec(g, g->rows[i].first, vt, x, y, z, 0u);
    }
    else if (op == WF_IR_OP_LOAD || op == WF_IR_OP_STORE)
    {
        value = wf_gang_memory(g, ins);
    }
    else if (op == WF_IR_OP_PHI2 || op == WF_IR_OP_SELECT)
    {
        const uint32_t mask = op == WF_IR_OP_PHI2 ? g->edges[b].second[g->part] : wf_gang_value(g, ins->op0);
        const uint32_t a = wf_gang_value(g, op == WF_IR_OP_PHI2 ? ins->op0 : ins->op2);
        const uint32_t other = wf_gang_value(g, ins->op1);
        value = wf_gang_blend(g, ty, a, other, mask);
    }
    else if (op >= WF_IR_OP_TRUNC && op <= WF_IR_OP_BITCAST)
    {
        value = wf_gang_cast(g, op, from, ty, wf_gang_value(g, ins->op0));
    }
    else if (ty == WF_IR_TY_I1 && (op == WF_IR_OP_XOR || op == WF_IR_OP_AND || op == WF_IR_OP_OR))
    {
        const uint32_t what = op == WF_IR_OP_XOR ? WF_VEC_KXOR : op == WF_IR_OP_AND ? WF_VEC_KAND : WF_VEC_KOR;
        const uint32_t x = wf_gang_value(g, ins->op0);
        const uint32_t y = wf_gang_value(g, ins->op1);
        value = wf_gang_bin(g, what, wf_ir_mask_type(g->lanes), x, y);
    }
    else if (op == WF_IR_OP_NEG || op == WF_IR_OP_FNEG || op == WF_IR_OP_NOT)
    {
        const uint32_t size = wf_gang_size(ty);
        const uint64_t bits = op == WF_IR_OP_NOT ? UINT64_MAX : op == WF_IR_OP_NEG ? 0u : UINT64_C(1) << (8u * size - 1u);
        const uint32_t x = wf_gang_constant(g, vt, size, bits, 0u);
        value = wf_gang_calc(g, op == WF_IR_OP_NEG ? WF_IR_OP_SUB : WF_IR_OP_XOR, ty, vt, x, wf_gang_value(g, ins->op0));
    }
    else if ((op >= WF_IR_OP_ADD && op <= WF_IR_OP_ASHR) || (op >= WF_IR_OP_FADD && op <= WF_IR_OP_FCMP) || op == WF_IR_OP_PTRADD)
    {
        const uint32_t x = wf_gang_value(g, ins->op0);
        const uint32_t y = wf_gang_value(g, ins->op1);
        if (op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP)
        {
            value = wf_gang_compare(g, from, op == WF_IR_OP_FCMP, wf_ir_aux_lo(fn->aux[i].imm_u64), x, y);
        }
        else if (op == WF_IR_OP_FMA)
        {
            value = wf_gang_vec(g, ty == WF_IR_TY_F32 ? WF_VEC_MADDF32 : WF_VEC_MADDF64, vt, x, y, wf_gang_value(g, ins->op2), 0u);
        }
        else if (wf_gang_integer_div(op))
        {
            value = wf_gang_divide(g, op, ty, x, y);
        }
        else
        {
            value = wf_gang_calc(g, op == WF_IR_OP_PTRADD ? WF_IR_OP_ADD : op, ty, vt, x, y);
        }
    }
    else
    {
        wf_gang_refuse(g, "unsupported operation in _Foreach");
    }
    return value;
}

static uint32_t wf_gang_union(WfGang* g, uint32_t a, uint32_t b)
{
    return a == BUSTER_WF_GANG_NONE || a == b || b == g->full ? b : a == g->full ? a :
           wf_gang_bin(g, WF_VEC_KOR, wf_ir_mask_type(g->lanes), a, b);
}

static void wf_gang_edge(WfGang* g, uint32_t b)
{
    const WfOptFunc* const fn = g->src;
    const uint32_t term = wf_gang_end(fn, b);
    const WfOptInst* const ins = &fn->insts[term];
    const bool fork = ins->op == WF_IR_OP_COND_BR;
    for (uint32_t p = 0u; p < g->parts; p += 1u)
    {
        g->part = p;
        const uint32_t active = g->edges[b].mask[p];
        const uint32_t cond = fork ? wf_gang_value(g, ins->op0) : active;
        for (uint32_t s = 0u; s < (fork ? 2u : 1u); s += 1u)
        {
            uint32_t ord = 0u;
            const uint32_t dst = wf_opt_term_succ_at(fn, b, s, &ord);
            if (dst != g->latch)
            {
                const uint8_t kt = wf_ir_mask_type(g->lanes);
                const uint32_t edge = s == 1u ? wf_gang_bin(g, WF_VEC_KANDN, kt, cond, active) :
                                      !fork || active == g->full ? cond : wf_gang_bin(g, WF_VEC_KAND, kt, cond, active);
                WfGangEdge* const e = &g->edges[dst];
                e->mask[p] = wf_gang_union(g, e->mask[p], edge);
                if (ord == 1u)
                {
                    e->second[p] = edge;
                }
            }
        }
    }
}

static void wf_gang_writes(WfGang* g, const WfOptBlock* bb)
{
    const WfOptFunc* const fn = g->src;
    // A block's writes are parallel. Read all their operands before updating a home.
    for (uint32_t j = 0u; j < bb->hw_count; j += 1u)
    {
        const WfOptHomeWrite w = fn->home_writes[bb->hw_off + j];
        const uint32_t h = w.home;
        WfGangState* const state = &g->state[h];
        const uint32_t prev = g->rows[fn->inst_count + h].vector[g->part];
        const uint32_t data = wf_gang_value(g, w.val);
        const uint32_t value = prev == BUSTER_WF_GANG_NONE ? data : wf_gang_blend(g, fn->home_tys[h], prev, data, g->active);
        state->last = value;
        if (state->carry != NULL && state->carry->op == WF_TOK_ASSIGN)
        {
            state->assigned[g->part] = wf_gang_union(g, state->assigned[g->part], g->active);
        }
    }
    for (uint32_t j = 0u; j < bb->hw_count; j += 1u)
    {
        const uint32_t h = fn->home_writes[bb->hw_off + j].home;
        g->rows[fn->inst_count + h].vector[g->part] = g->state[h].last;
    }
}

static void wf_gang_masks(WfGang* g, bool tail)
{
    const uint32_t none = BUSTER_WF_GANG_NONE;
    const uint8_t kt = wf_ir_mask_type(g->lanes);
    const uint8_t it = WF_IR_TY_I8 + kt - WF_IR_TY_K8;
    const uint64_t ones = UINT64_MAX >> (64u - g->lanes);
    g->full = wf_gang_literal(g, kt, ones);
    uint32_t all = none;
    if (tail)
    {
        // This block has 1..W-1 turns left. Both shifts, including the W=64
        // case, have a count strictly below 64.
        const uint8_t ty = g->src->home_tys[g->loop->iv];
        const uint32_t n = wf_gang_conversion(g, ty, WF_IR_TY_I64, g->remaining);
        const uint32_t shift = wf_gang_op(g, WF_IR_OP_SUB, WF_IR_TY_I64, wf_gang_literal(g, WF_IR_TY_I64, 64u), n);
        all = wf_gang_op(g, WF_IR_OP_LSHR, WF_IR_TY_I64, wf_gang_literal(g, WF_IR_TY_I64, UINT64_MAX), shift);
    }
    for (uint32_t p = 0u; p < g->parts; p += 1u)
    {
        uint32_t mask = g->full;
        if (tail)
        {
            const uint32_t offset = p * g->lanes;
            uint32_t bits = p == 0u ? all : wf_gang_op(g, WF_IR_OP_LSHR, WF_IR_TY_I64, all, wf_gang_literal(g, WF_IR_TY_I64, offset));
            if (g->lanes < 8u)
            {
                bits = wf_gang_op(g, WF_IR_OP_AND, WF_IR_TY_I64, bits, wf_gang_literal(g, WF_IR_TY_I64, ones));
            }
            mask = wf_gang_un(g, WF_VEC_KFROM, kt, wf_gang_conversion(g, WF_IR_TY_I64, it, bits));
        }
        g->edges[g->head + 1u].mask[p] = mask;
    }
}

// An arithmetic run has a constant count per row. Its exclusive prefix is
// (row - first) * parts. Assign all its result numbers before reading operands,
// so dependent expressions need no serial fixups. Broadcast each source row's
// template across its parts, then transpose 16 columns to the IR's 16-byte rows.
static void wf_gang_arithmetic(WfGang* g, uint32_t first, uint32_t end)
{
    WfOptFunc* const fn = &g->out.fn;
    const uint32_t n = (end - first) * g->parts;
    if (n > fn->inst_cap - fn->inst_count)
    {
        g->out.full = true;
        wf_gang_refuse(g, "too many arithmetic rows");
    }
    else
    {
        const __m512i lanes = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
        const __m512i parts = _mm512_and_si512(lanes, _mm512_set1_epi32((int)g->parts - 1));
        const __m512i row = _mm512_srlv_epi32(lanes, _mm512_set1_epi32((int)wf_gang_log(g->parts)));
        const __m512i pair = _mm512_setr_epi32(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
        const __m512i quad = _mm512_setr_epi32(0, 1, 16, 17, 2, 3, 18, 19, 4, 5, 20, 21, 6, 7, 22, 23);
        for (uint32_t i = first; i < end; i += 1u)
        {
            const uint32_t dst = fn->inst_count + (i - first) * g->parts;
            _mm256_storeu_si256((__m256i*)g->rows[i].vector, _mm512_castsi512_si256(_mm512_add_epi32(_mm512_set1_epi32((int)dst), lanes)));
        }
        for (uint32_t off = 0u; off < n; off += 16u)
        {
            const uint32_t len = n - off < 16u ? n - off : 16u;
            const uint32_t start = first + off / g->parts;
            const uint32_t stride = sizeof(WfGangRow) / sizeof(uint32_t);
            uint32_t a[16], b[16], heads[16], ops[16];
            uint32_t unif_a = 0u, unif_b = 0u;
            for (uint32_t k = 0u; k < len / g->parts; k += 1u)
            {
                const WfOptInst ins = g->src->insts[start + k];
                a[k] = ins.op0 * stride;
                b[k] = ins.op1 * stride;
                unif_a |= (uint32_t)(g->rows[ins.op0].stride == 0) << k;
                unif_b |= (uint32_t)(g->rows[ins.op1].stride == 0) << k;
                heads[k] = WF_IR_OP_VEC_BIN | ((uint32_t)wf_gang_vty(g, ins.ty) << 8);
                ops[k] = g->rows[start + k].binary;
            }
            const __mmask16 m = (__mmask16)((1u << (len / g->parts)) - 1u);
            const __mmask16 valid = (__mmask16)((1u << len) - 1u);
            const __m512i h = _mm512_permutexvar_epi32(row, _mm512_maskz_loadu_epi32(m, heads));
            const __m512i op = _mm512_permutexvar_epi32(row, _mm512_maskz_loadu_epi32(m, ops));
            const __m512i ix = _mm512_permutexvar_epi32(row, _mm512_maskz_loadu_epi32(m, a));
            const __m512i iy = _mm512_permutexvar_epi32(row, _mm512_maskz_loadu_epi32(m, b));
            const __m512i bits = _mm512_sllv_epi32(_mm512_set1_epi32(1), row);
            const __mmask16 vx = _mm512_testn_epi32_mask(bits, _mm512_set1_epi32((int)unif_a));
            const __mmask16 vy = _mm512_testn_epi32_mask(bits, _mm512_set1_epi32((int)unif_b));
            const void* const base = g->rows[0].vector;
            const __m512i x = _mm512_mask_i32gather_epi32(lanes, valid, _mm512_mask_add_epi32(ix, vx, ix, parts), base, 4);
            const __m512i y = _mm512_mask_i32gather_epi32(lanes, valid, _mm512_mask_add_epi32(iy, vy, iy, parts), base, 4);
            for (uint32_t j = 0u; j < len; j += 4u)
            {
                const uint32_t dst = fn->inst_count + off + j;
                const __m512i indexes = _mm512_add_epi32(pair, _mm512_set1_epi32((int)j));
                const __m512i hx = _mm512_permutex2var_epi32(h, indexes, x);
                const __m512i yz = _mm512_permutex2var_epi32(y, indexes, _mm512_set1_epi32(-1));
                const __m512i positions = _mm512_add_epi32(_mm512_srli_epi32(lanes, 2), _mm512_set1_epi32((int)j));
                const __m512i aux = _mm512_maskz_mov_epi32(0x1111u, _mm512_permutexvar_epi32(positions, op));
                const __mmask16 live = len - j >= 4u ? 0xffffu : (__mmask16)((1u << ((len - j) * 4u)) - 1u);
                _mm512_mask_storeu_epi32(fn->insts + dst, live, _mm512_permutex2var_epi32(hx, quad, yz));
                _mm512_mask_storeu_epi32(fn->aux + dst, live, aux);
            }
        }
        fn->inst_count += n;
    }
}

// Where an operand needs a splat, a lane offset or another conversion, materialize
// that one separately. Within the run a reference to an earlier result is ready.
static uint32_t wf_gang_ready(const WfGang* g, uint32_t first, uint32_t limit)
{
    uint32_t i = first;
    while (i < limit && g->rows[i].binary != 0u)
    {
        const WfOptInst ins = g->src->insts[i];
        const bool a = (ins.op0 >= first && ins.op0 < i) || g->rows[ins.op0].vector[0] != BUSTER_WF_GANG_NONE;
        const bool b = (ins.op1 >= first && ins.op1 < i) || g->rows[ins.op1].vector[0] != BUSTER_WF_GANG_NONE;
        if (!a || !b)
        {
            break;
        }
        i += 1u;
    }
    return i;
}


static void wf_gang_body(WfGang* g, bool tail)
{
    const WfOptFunc* const fn = g->src;
    const uint32_t none = BUSTER_WF_GANG_NONE;
    memset(g->edges + g->head, 0xff, (g->exit - g->head) * sizeof(*g->edges));
    for (uint32_t v = 0u; v < fn->inst_count + fn->home_count; v += 1u)
    {
        memset(g->rows[v].vector, 0xff, sizeof(g->rows[v].vector));
        if (g->rows[v].broadcast != 0u)
        {
            g->rows[v].vector[0] = g->rows[v].broadcast;
        }
    }
    for (uint32_t h = 0u; h < fn->home_count; h += 1u)
    {
        WfGangState* const state = &g->state[h];
        if (state->carry != NULL)
        {
            for (uint32_t p = 0u; p < g->parts; p += 1u)
            {
                state->assigned[p] = none;
                if (state->carry->op != WF_TOK_ASSIGN)
                {
                    g->rows[fn->inst_count + h].vector[p] = g->out.fn.inst_cap + state->home + p;
                }
            }
        }
    }
    wf_gang_masks(g, tail);
    for (uint32_t b = g->head + 1u; b < g->latch && g->why == NULL; b += 1u)
    {
        const WfOptBlock* const bb = &fn->blocks[b];
        for (uint32_t i = bb->inst_off; i < wf_gang_end(fn, b) && g->why == NULL; i += 1u)
        {
            WfGangRow* const r = &g->rows[i];
            const WfOptInst ins = fn->insts[i];
            if (r->binary != 0u)
            {
                const uint32_t end = wf_gang_ready(g, i, wf_gang_end(fn, b));
                if ((end - i) * g->parts >= 8u)
                {
                    wf_gang_arithmetic(g, i, end);
                    i = end - 1u;
                    continue;
                }
            }
            if (r->skip)
            {
                continue;
            }
            if (r->stride != BUSTER_WF_GANG_VARY)
            {
                WfOptInst copy = ins;
                const uint32_t count = wf_ir_op_operand_count_tbl[ins.op];
                if (count >= 1u)
                {
                    copy.op0 = wf_gang_scalar(g, ins.op0);
                }
                if (count >= 2u)
                {
                    copy.op1 = wf_gang_scalar(g, ins.op1);
                }
                r->scalar = wf_rewrite_emit(&g->out, copy, fn->aux[i]);
            }
            else if (!(ins.op == WF_IR_OP_PTRADD && r->address && r->uses == 1u))
            {
                for (uint32_t p = 0u; p < g->parts && g->why == NULL; p += 1u)
                {
                    g->part = p;
                    g->active = g->edges[b].mask[p];
                    r->vector[p] = wf_gang_row(g, i, b);
                }
            }
        }
        if (g->why == NULL)
        {
            const uint32_t join = g->rows[wf_gang_end(fn, b)].combine;
            if (join != 0u)
            {
                g->edges[join] = g->edges[b];
                b = join - 1u;
                continue;
            }
            wf_gang_edge(g, b);
            for (uint32_t p = 0u; p < g->parts; p += 1u)
            {
                g->part = p;
                g->active = g->edges[b].mask[p];
                wf_gang_writes(g, bb);
            }
        }
    }
    for (uint32_t h = 0u; h < fn->home_count && g->why == NULL; h += 1u)
    {
        const WfGangState* const state = &g->state[h];
        if (state->carry != NULL)
        {
            uint32_t last = g->out.fn.inst_cap + h;
            for (uint32_t p = 0u; p < g->parts; p += 1u)
            {
                const uint32_t value = g->rows[fn->inst_count + h].vector[p];
                if (state->carry->op != WF_TOK_ASSIGN)
                {
                    wf_rewrite_write(&g->out, state->home + p, value);
                }
                else if (state->assigned[p] != none)
                {
                    last = wf_gang_last(g, fn->home_tys[h], last, value, state->assigned[p]);
                }
            }
            if (state->carry->op == WF_TOK_ASSIGN)
            {
                wf_rewrite_write(&g->out, h, last);
            }
        }
    }
}

static void wf_gang_build(WfGang* g)
{
    WfRewrite* const out = &g->out;
    const uint32_t setup = g->head + 1u;
    const uint32_t body = setup + 1u;
    const uint32_t test = body + 1u;
    const uint32_t tail = test + 1u;
    const uint32_t finish = tail + 1u;
    const uint32_t iv = out->fn.inst_cap + g->loop->iv;
    const uint8_t it = g->src->home_tys[g->loop->iv];
    const uint8_t ty = wf_verify_val_ty(g->src, g->initial);
    const uint32_t initial = wf_gang_scalar(g, g->initial);
    const uint32_t bound = wf_gang_scalar(g, g->bound);
    const uint64_t step = (uint64_t)g->loop->step;
    const uint64_t stride = g->loop->step > 0 ? step : 0u - step;
    wf_rewrite_begin(out);
    const uint32_t one = wf_gang_literal(g, ty, 1u);
    const uint32_t width = wf_gang_literal(g, ty, g->loop->lanes);
    const uint32_t distance = g->loop->step > 0 ? wf_gang_op(g, WF_IR_OP_SUB, ty, bound, initial) : wf_gang_op(g, WF_IR_OP_SUB, ty, initial, bound);
    uint32_t count = distance;
    if (stride != 1u)
    {
        const uint32_t last = g->inclusive ? distance : wf_gang_op(g, WF_IR_OP_SUB, ty, distance, one);
        count = wf_gang_op(g, WF_IR_OP_UDIV, ty, last, wf_gang_literal(g, ty, stride));
    }
    if (g->inclusive || stride != 1u)
    {
        count = wf_gang_op(g, WF_IR_OP_ADD, ty, count, one);
    }
    // Keep the bound for full turns invariant. The latch then needs only one
    // add and a comparison, and no running count or second induction variable.
    const uint32_t mask = wf_gang_literal(g, ty, g->loop->lanes - 1u);
    g->remaining = wf_gang_op(g, WF_IR_OP_AND, ty, count, mask);
    uint32_t stop = 0u;
    if (step == 1u && !g->inclusive)
    {
        stop = wf_gang_op(g, WF_IR_OP_SUB, ty, bound, g->remaining);
    }
    else
    {
        const uint32_t turns = wf_gang_op(g, WF_IR_OP_SUB, ty, count, g->remaining);
        const uint32_t advance = wf_gang_op(g, WF_IR_OP_MUL, ty, turns, wf_gang_literal(g, ty, step));
        stop = wf_gang_op(g, WF_IR_OP_ADD, ty, initial, advance);
    }
    stop = wf_gang_conversion(g, ty, it, stop);
    g->remaining = wf_gang_conversion(g, ty, it, g->remaining);
    wf_gang_initialize(g);
    for (uint32_t i = 0u; i < g->src->blocks[g->head].inst_off; i += 1u)
    {
        const uint8_t type = g->src->insts[i].ty;
        if (g->rows[i].uses != 0u && g->src->insts[i].op == WF_IR_OP_PARAM && type != WF_IR_TY_PTR &&
            type != WF_IR_TY_I1 && wf_gang_size(type) * g->lanes <= 64u)
        {
            g->rows[i].vector[0] = BUSTER_WF_GANG_NONE;
            g->rows[i].broadcast = wf_gang_value(g, i);
        }
    }
    const uint32_t enough = wf_rewrite_op(out, WF_IR_OP_ICMP, WF_IR_TY_I1, count, width, WF_IR_ICMP_UGE);
    wf_rewrite_branch(out, enough, body, tail);

    wf_rewrite_begin(out);
    wf_gang_body(g, false);
    const uint32_t delta = wf_gang_literal(g, it, step * g->loop->lanes);
    const uint32_t next = wf_gang_op(g, WF_IR_OP_ADD, it, iv, delta);
    wf_rewrite_write(out, g->loop->iv, next);
    const uint32_t again = wf_rewrite_op(out, WF_IR_OP_ICMP, WF_IR_TY_I1, next, stop, WF_IR_ICMP_NE);
    wf_rewrite_branch(out, again, body, test);

    wf_rewrite_begin(out);
    const uint32_t more = wf_rewrite_op(out, WF_IR_OP_ICMP, WF_IR_TY_I1, g->remaining, wf_gang_literal(g, it, 0u), WF_IR_ICMP_NE);
    wf_rewrite_branch(out, more, tail, finish);

    wf_rewrite_begin(out);
    wf_gang_body(g, true);
    const uint32_t rest = step == 1u ? g->remaining : wf_gang_op(g, WF_IR_OP_MUL, it, g->remaining, wf_gang_literal(g, it, step));
    wf_rewrite_write(out, g->loop->iv, wf_gang_op(g, WF_IR_OP_ADD, it, iv, rest));
    wf_rewrite_branch(out, 0u, finish, finish);

    wf_rewrite_begin(out);
    wf_gang_finish(g);
    wf_rewrite_branch(out, 0u, finish + 1u, finish + 1u);
}

static void wf_gang_copy(WfGang* g, uint32_t b)
{
    WfRewrite* const out = &g->out;
    const WfOptFunc* const fn = g->src;
    const WfOptBlock* const bb = &fn->blocks[b];
    wf_rewrite_begin(out);
    WfOptBlock* const dst = &out->fn.blocks[out->fn.block_count - 1u];
    dst->phi_count = bb->phi_count;
    for (uint32_t j = 0u; j < bb->hw_count; j += 1u)
    {
        const WfOptHomeWrite w = fn->home_writes[bb->hw_off + j];
        wf_rewrite_write(out, w.home, w.val);
    }
    for (uint32_t i = bb->inst_off; i <= wf_gang_end(fn, b); i += 1u)
    {
        WfOptInst ins = fn->insts[i];
        WfOptInstAux aux = fn->aux[i];
        if (ins.op == WF_IR_OP_BR)
        {
            aux.imm_u64 = g->block[wf_ir_aux_lo(aux.imm_u64)];
        }
        else if (ins.op == WF_IR_OP_COND_BR)
        {
            ins.op1 = b == g->head ? g->head + 1u : g->block[ins.op1];
            ins.op2 = g->block[ins.op2];
            if (b == g->head)
            {
                aux.meta = 0u;
            }
        }
        else if (ins.op == WF_IR_OP_BR_TABLE || ins.op == WF_IR_OP_INDIRECT_BR || ins.op == WF_IR_OP_BLOCKADDR)
        {
            wf_gang_refuse(g, "unsupported control flow around the region");
        }
        g->map[i] = wf_rewrite_emit(out, ins, aux);
    }
    dst->inst_count = bb->inst_count;
    dst->hw_count = bb->hw_count;
}

static void wf_gang_remap(WfGang* g)
{
    WfOptFunc* const fn = &g->out.fn;
    const WfOptFunc* const src = g->src;
    uint32_t* const numbers = wf_opt_ir_arena_alloc(g->arena, (size_t)(fn->inst_count + fn->home_count) * sizeof(*numbers), 64u);
    if (numbers == NULL)
    {
        wf_gang_refuse(g, "no room for the gang value map");
    }
    else
    {
        for (uint32_t i = 0u; i < fn->inst_count + fn->home_count; i += 1u)
        {
            numbers[i] = i;
        }
        const uint32_t* const homes = numbers + fn->inst_count;
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            const WfOptBlock* const bb = &fn->blocks[b];
            const bool old = b <= g->head || b >= g->head + 6u;
            const uint32_t base = old ? src->inst_count : fn->inst_cap;
            const uint32_t* const map = old ? g->map : numbers;
            for (uint32_t i = bb->inst_off; i <= wf_gang_end(fn, b); i += 1u)
            {
                WfOptInst* const ins = &fn->insts[i];
                if (ins->op == WF_IR_OP_PHI2)
                {
                    ins->op0 = wf_hts_remap_val(ins->op0, base, fn->home_count, map, homes);
                    ins->op1 = wf_hts_remap_val(ins->op1, base, fn->home_count, map, homes);
                }
                else if (ins->op == WF_IR_OP_PHI)
                {
                    // A surrounding tail loop keeps its incoming edges in
                    // order. Its backedge operands may follow the region.
                    const uint32_t off = wf_ir_aux_lo(fn->aux[i].imm_u64);
                    const uint32_t n = wf_ir_aux_hi(fn->aux[i].imm_u64);
                    for (uint32_t j = 0u; j < n; j += 1u)
                    {
                        fn->phi_args[off + j] = wf_hts_remap_val(fn->phi_args[off + j], base, fn->home_count, map, homes);
                    }
                }
                else
                {
                    wf_hts_remap_inst(fn, i, base, fn->home_count, map, homes);
                }
            }
            for (uint32_t j = 0u; j < bb->hw_count; j += 1u)
            {
                WfOptHomeWrite* const w = &fn->home_writes[bb->hw_off + j];
                w->val = wf_hts_remap_val(w->val, base, fn->home_count, map, homes);
            }
        }
        if (!wf_opt_func_rebuild_cfg(g->arena, fn) || !wf_opt_analyze_cfg_fastpath(g->arena, fn))
        {
            wf_gang_refuse(g, "cannot rebuild the gang control flow");
        }
    }
}

static void wf_gang_space(WfGang* g)
{
    const WfOptFunc* const src = g->src;
    WfOptFunc* const fn = &g->out.fn;
    WfOptIrArena* const arena = g->arena;
    *fn = *src;
    fn->home_write_count = 0u;
    fn->inst_count = 0u;
    fn->block_count = 0u;
    fn->block_cap = src->block_count + 5u;
    const uint32_t n = src->blocks[g->exit].inst_off - src->blocks[g->head].inst_off;
    const uint32_t extra = 128u + g->parts * (32u + n * 12u + src->home_count * 48u);
    fn->inst_cap = src->inst_count + extra;
    fn->home_cap = src->home_count * (g->parts + 1u) + 1u;
    fn->home_write_cap = src->home_write_count + 3u * fn->home_cap + 8u;
    fn->const_pool_cap = src->const_pool_count + extra;
    fn->blocks = wf_opt_ir_arena_alloc(arena, (size_t)fn->block_cap * sizeof(*fn->blocks), 64u);
    fn->insts = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_cap * sizeof(*fn->insts), 64u);
    fn->aux = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_cap * sizeof(*fn->aux), 64u);
    fn->home_tys = wf_opt_ir_arena_alloc(arena, fn->home_cap, 64u);
    fn->home_writes = wf_opt_ir_arena_alloc(arena, (size_t)fn->home_write_cap * sizeof(*fn->home_writes), 64u);
    fn->const_pool = wf_opt_ir_arena_alloc(arena, (size_t)fn->const_pool_cap * sizeof(*fn->const_pool), 64u);
    fn->call_args = wf_opt_ir_arena_alloc(arena, (size_t)src->call_arg_count * sizeof(*fn->call_args), 64u);
    fn->call_arg_cap = src->call_arg_count;
    fn->phi_args = wf_opt_ir_arena_alloc(arena, (size_t)src->phi_arg_count * sizeof(*fn->phi_args), 64u);
    fn->phi_arg_cap = src->phi_arg_count;
    if (fn->blocks == NULL || fn->insts == NULL || fn->aux == NULL || fn->home_tys == NULL ||
        fn->home_writes == NULL || fn->const_pool == NULL || fn->call_args == NULL || fn->phi_args == NULL)
    {
        wf_gang_refuse(g, "no room for gang rows");
    }
    else
    {
        memcpy(fn->home_tys, src->home_tys, src->home_count);
        if (src->phi_arg_count != 0u)
        {
            memcpy(fn->phi_args, src->phi_args, (size_t)src->phi_arg_count * sizeof(*fn->phi_args));
        }
        if (src->call_arg_count != 0u)
        {
            memcpy(fn->call_args, src->call_args, (size_t)src->call_arg_count * sizeof(*fn->call_args));
        }
        if (src->const_pool_count != 0u)
        {
            memcpy(fn->const_pool, src->const_pool, (size_t)src->const_pool_count * sizeof(*fn->const_pool));
        }
        for (uint32_t b = 0u; b < src->block_count; b += 1u)
        {
            g->block[b] = b <= g->head ? b : b >= g->exit ? g->head + 6u + (b - g->exit) : UINT32_MAX;
        }
    }
}

static const char* wf_gang_region(WfOptIrArena* arena, WfOptFunc* fn, WfSpmdLoop* loop, uint32_t request)
{
    WfGang g = { .arena = arena, .src = fn, .loop = loop };
    g.map = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_count * sizeof(*g.map), 64u);
    g.block = wf_opt_ir_arena_alloc(arena, (size_t)fn->block_count * sizeof(*g.block), 64u);
    g.rows = wf_opt_ir_arena_zalloc(arena, (size_t)(fn->inst_count + fn->home_count) * sizeof(*g.rows), 64u);
    g.edges = wf_opt_ir_arena_alloc(arena, (size_t)fn->block_count * sizeof(*g.edges), 64u);
    g.state = wf_opt_ir_arena_zalloc(arena, (size_t)fn->home_count * sizeof(*g.state), 64u);
    if (g.map == NULL || g.block == NULL || g.rows == NULL || g.edges == NULL || g.state == NULL)
    {
        wf_gang_refuse(&g, "no room for the gang plan");
    }
    for (uint32_t b = 1u; b < fn->block_count; b += 1u)
    {
        const uint32_t i = wf_gang_end(fn, b);
        if (fn->insts[i].op == WF_IR_OP_COND_BR && fn->aux[i].meta == loop->start)
        {
            g.head = b;
        }
    }
    if (g.head == 0u)
    {
        wf_gang_refuse(&g, "no region header in B1");
    }
    if (g.why == NULL)
    {
        wf_gang_order(&g);
    }
    if (g.why == NULL)
    {
        wf_gang_plan(&g, request);
        wf_gang_space(&g);
    }
    if (g.why == NULL)
    {
        for (uint32_t b = 0u; b <= g.head; b += 1u)
        {
            wf_gang_copy(&g, b);
        }
        wf_gang_build(&g);
        for (uint32_t b = g.exit; b < fn->block_count; b += 1u)
        {
            wf_gang_copy(&g, b);
        }
        if (g.out.full)
        {
            wf_gang_refuse(&g, "too many gang rows");
        }
    }
    if (g.why == NULL)
    {
        wf_gang_remap(&g);
    }
    if (g.why == NULL)
    {
        *fn = g.out.fn;
    }
    return g.why;
}

static BUSTER_WF_COLD WfOptFunc* wf_gang_try(WfOptIrArena* arena, WfOptFunc* fn, const WfOptFnDesc* desc, const WfOptCfg* cfg, const char** why)
{
    WfOptFunc* saved = NULL;
    const uint64_t isa = wf_ir_type_isa(WF_IR_TY_V512);
    if ((desc->flags & BUSTER_WF_OPT_FN_OPT_ELIGIBLE) == 0u)
    {
        *why = "excluded by --bisect-fn";
    }
    else if (cfg->opt_level == WF_OPT_O0 && !wf_spmd_required(desc->spmd))
    {
        *why = "serial _Foreach at -O0";
    }
    else if ((fn->flags & BUSTER_WF_IR_FN_FENV) != 0u)
    {
        *why = "FENV_ACCESS ON in this function";
    }
    else if ((fn->isa & isa) != isa)
    {
        *why = "the target lacks AVX-512";
    }
    else
    {
        saved = wf_opt_ir_arena_alloc(arena, sizeof(*saved), 64u);
        if (saved == NULL)
        {
            *why = "no room for the original function";
        }
        else
        {
            *saved = *fn;
            for (WfSpmdLoop* loop = desc->spmd; loop != NULL && *why == NULL; loop = loop->next)
            {
                *why = wf_gang_region(arena, fn, loop, cfg->spmd_lanes);
            }
        }
    }
    return saved;
}
