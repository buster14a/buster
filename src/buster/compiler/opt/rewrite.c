// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Row, home and block writers shared by the passes from IR to IR just before B2, and the copy of a function that those make whose
// rows mostly stay as they are.
#pragma once

#include <buster/compiler/opt/ir.c>

// For a part that stands alone in a profile, and away from the code that all functions need.
#define BUSTER_WF_PASS_OUTLINE __attribute__((noinline, section(".text.unlikely.")))

typedef struct WfRewrite WfRewrite;
struct WfRewrite
{
    WfOptFunc fn;
    bool full;
};

static uint32_t wf_rewrite_emit(WfRewrite* w, WfOptInst inst, WfOptInstAux aux)
{
    WfOptFunc* const fn = &w->fn;
    uint32_t id = 0u;
    if (fn->inst_count < fn->inst_cap)
    {
        id = fn->inst_count;
        fn->insts[id] = inst;
        fn->aux[id] = aux;
        fn->inst_count += 1u;
    }
    else
    {
        w->full = true;
    }
    return id;
}

static uint32_t wf_rewrite_op(WfRewrite* w, uint8_t op, uint8_t ty, uint32_t a, uint32_t b, uint64_t imm)
{
    const WfOptInst inst = {
        .op = op,
        .ty = ty,
        .flags = (wf_ir_op_traits[op] & WF_IR_TR_INT_WRAP) != 0u ? BUSTER_WF_IR_F_WRAP : 0u,
        .op0 = a,
        .op1 = b,
        .op2 = BUSTER_WF_IR_VAL_NONE,
    };
    return wf_rewrite_emit(w, inst, (WfOptInstAux){ .imm_u64 = imm });
}

static uint32_t wf_rewrite_literal(WfRewrite* w, uint8_t ty, uint64_t n)
{
    return wf_rewrite_op(w, WF_IR_OP_ICONST, ty, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, n);
}

static void wf_rewrite_write(WfRewrite* w, uint32_t home, uint32_t val)
{
    WfOptFunc* const fn = &w->fn;
    if (fn->home_write_count < fn->home_write_cap)
    {
        fn->home_writes[fn->home_write_count] = (WfOptHomeWrite){ .home = home, .val = val };
        fn->home_write_count += 1u;
    }
    else
    {
        w->full = true;
    }
}

static void wf_rewrite_begin(WfRewrite* w)
{
    WfOptFunc* const fn = &w->fn;
    if (fn->block_count < fn->block_cap)
    {
        fn->blocks[fn->block_count] = (WfOptBlock){
            .inst_off = fn->inst_count,
            .hw_off = fn->home_write_count,
        };
        fn->block_count += 1u;
    }
    else
    {
        w->full = true;
    }
}

static void wf_rewrite_branch(WfRewrite* w, uint32_t test, uint32_t yes, uint32_t no)
{
    WfOptFunc* const fn = &w->fn;
    WfOptBlock* const bb = &fn->blocks[fn->block_count - 1u];
    if (yes == no)
    {
        wf_rewrite_op(w, WF_IR_OP_BR, WF_IR_TY_VOID, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, yes);
    }
    else
    {
        const WfOptInst term = {
            .op = WF_IR_OP_COND_BR,
            .ty = WF_IR_TY_VOID,
            .op0 = test,
            .op1 = yes,
            .op2 = no,
        };
        wf_rewrite_emit(w, term, (WfOptInstAux){ 0 });
    }
    bb->inst_count = fn->inst_count - bb->inst_off;
    bb->hw_count = fn->home_write_count - bb->hw_off;
}

// The operations, types and flags of the 16 rows of G from I on, 0 for those behind the last.
static inline __m512i wf_ir_heads16(const WfOptFunc* g, uint32_t i)
{
    const uint32_t left = g->inst_count - i;
    const uint64_t dwords = left < 16u ? _bzhi_u64(UINT64_MAX, 4u * left) : UINT64_MAX;
    const __m512i firsts = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 0, 4, 8, 12, 16, 20, 24, 28);
    const WfOptInst* const in = g->insts + i;
    const __m512i low = _mm512_permutex2var_epi32(_mm512_maskz_loadu_epi32((__mmask16)dwords, (const void*)in), firsts,
                                                  _mm512_maskz_loadu_epi32((__mmask16)(dwords >> 16), (const void*)(in + 4u)));
    const __m512i high = _mm512_permutex2var_epi32(_mm512_maskz_loadu_epi32((__mmask16)(dwords >> 32), (const void*)(in + 8u)), firsts,
                                                   _mm512_maskz_loadu_epi32((__mmask16)(dwords >> 48), (const void*)(in + 12u)));
    const __m512i all = _mm512_mask_mov_epi64(low, 0xF0u, high);
    return all;
}

static uint8_t wf_rewrite_ty(const WfOptFunc* fn, uint32_t v)
{
    return v < fn->inst_count ? fn->insts[v].ty : v - fn->inst_count < fn->home_count ? fn->home_tys[v - fn->inst_count] : WF_IR_TY_VOID;
}

// ---------------------------------------------------------------------------
// A function of one's own
// ---------------------------------------------------------------------------

static void* wf_private_array(WfOptIrArena* arena, const void* from, uint32_t count, size_t size, bool* full)
{
    void* const to = wf_opt_ir_arena_alloc(arena, ((size_t)count + 1) * size, 64);
    *full = *full || to == NULL;
    if (to != NULL && count != 0)
    {
        memcpy(to, from, (size_t)count * size);
    }
    return to;
}

// FN with rows, blocks and edges that a pass may change. If it's SHARED, so that they go into other functions as they are, they are copied first, and
// *SAVED has it as it was. Then it's SHARED no more. *FULL if there is no room, and FN as it is.
static WfOptFunc* wf_private(WfOptIrArena* arena, WfOptFunc* fn, WfOptFunc** saved, bool* shared, bool* full)
{
    if (*shared)
    {
        WfOptFunc copy = *fn;
        copy.insts = wf_private_array(arena, fn->insts, fn->inst_count, sizeof(*fn->insts), full);
        copy.aux = wf_private_array(arena, fn->aux, fn->inst_count, sizeof(*fn->aux), full);
        copy.blocks = wf_private_array(arena, fn->blocks, fn->block_count, sizeof(*fn->blocks), full);
        copy.preds = wf_private_array(arena, fn->preds, fn->pred_count, sizeof(*fn->preds), full);
        copy.succs = wf_private_array(arena, fn->succs, fn->succ_count, sizeof(*fn->succs), full);
        copy.phi_args = wf_private_array(arena, fn->phi_args, fn->phi_arg_count, sizeof(*fn->phi_args), full);
        copy.call_args = wf_private_array(arena, fn->call_args, fn->call_arg_count, sizeof(*fn->call_args), full);
        copy.switch_cases = wf_private_array(arena, fn->switch_cases, fn->switch_case_count, sizeof(*fn->switch_cases), full);
        copy.ind_targets = wf_private_array(arena, fn->ind_targets, fn->ind_target_count, sizeof(*fn->ind_targets), full);
        copy.home_writes = wf_private_array(arena, fn->home_writes, fn->home_write_count, sizeof(*fn->home_writes), full);
        WfOptFunc* const old = wf_private_array(arena, fn, 1, sizeof(*fn), full);
        if (!*full)
        {
            *saved = old;
            *fn = copy;
            *shared = false;
        }
    }
    return fn;
}

// ---------------------------------------------------------------------------
// A copy with other rows between the old ones
// ---------------------------------------------------------------------------

// A new row's number while the copy is made. The others are the source's until wf_copy_renumber.
#define BUSTER_WF_COPY_NEW ((uint32_t)1 << 31)

typedef struct WfCopy WfCopy;
struct WfCopy
{
    WfRewrite out;
    const WfOptFunc* src;
    uint32_t* map; // each of the source's rows in the copy, or a new one
};

// The lanes of a register that the next LEFT words fill. bzhi alone reads no more than the low byte of a count.
static inline __mmask16 wf_copy_lanes(uint32_t left)
{
    return (__mmask16)_bzhi_u32(0xFFFF, left < 16 ? left : 16);
}

// Copies the rows [FROM, TO), which stay as they are but for their numbers.
static void wf_copy_rows(WfCopy* c, uint32_t from, uint32_t to)
{
    WfOptFunc* const fn = &c->out.fn;
    const uint32_t n = to - from;
    if (n > fn->inst_cap - fn->inst_count)
    {
        c->out.full = true;
    }
    else if (n != 0)
    {
        const uint32_t at = fn->inst_count;
        memcpy(fn->insts + at, c->src->insts + from, (size_t)n * sizeof(*fn->insts));
        memcpy(fn->aux + at, c->src->aux + from, (size_t)n * sizeof(*fn->aux));
        __m512i v = _mm512_add_epi32(_mm512_set1_epi32((int)at), _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
        for (uint32_t k = 0; k < n; k += 16)
        {
            _mm512_mask_storeu_epi32((void*)(c->map + from + k), wf_copy_lanes(n - k), v);
            v = _mm512_add_epi32(v, _mm512_set1_epi32(16));
        }
        fn->inst_count += n;
    }
}

// The copy's numbers for the values in the lanes WANT of V: rows that were copied, homes, which come behind the rows, and
// new rows. What is no value stays.
static inline __m512i wf_copy_numbers(const WfCopy* c, __m512i v, __mmask16 want)
{
    const uint32_t ni = c->src->inst_count;
    const __m512i rows = _mm512_set1_epi32((int)ni);
    const __m512i homes = _mm512_set1_epi32((int)(ni + c->src->home_count));
    const __mmask16 row = _mm512_mask_cmplt_epu32_mask(want, v, rows);
    const __mmask16 home = _mm512_mask_cmplt_epu32_mask((__mmask16)(want & ~row), v, homes);
    const __mmask16 made = _mm512_mask_cmpneq_epi32_mask((__mmask16)(want & _mm512_movepi32_mask(v)), v, _mm512_set1_epi32(-1));
    __m512i out = _mm512_mask_i32gather_epi32(v, row, v, (const void*)c->map, 4);
    out = _mm512_mask_add_epi32(out, home, v, _mm512_set1_epi32((int)(c->out.fn.inst_count - ni)));
    return _mm512_mask_blend_epi32(made, out, _mm512_and_si512(v, _mm512_set1_epi32((int)~BUSTER_WF_COPY_NEW)));
}

// The same for COUNT words at V, of which each group of 16 has the lanes WANT.
static void wf_copy_renumber_words(const WfCopy* c, uint32_t* v, uint32_t count, __mmask16 want)
{
    for (uint32_t k = 0; k < count; k += 16)
    {
        const __mmask16 live = wf_copy_lanes(count - k);
        const __m512i words = _mm512_maskz_loadu_epi32(live, (const void*)(v + k));
        _mm512_mask_storeu_epi32((void*)(v + k), live, wf_copy_numbers(c, words, (__mmask16)(live & want)));
    }
}

// Which of an operation's three operands are values. What a call and a phi of many take stands elsewhere.
static const _Alignas(64) uint8_t wf_copy_operands[128] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits)                                                                             \
    [WF_IR_OP_##name] = WF_IR_OP_##name == WF_IR_OP_PHI2 ? 6                                                                         \
                        : WF_IR_OP_##name == WF_IR_OP_RET || WF_IR_OP_##name == WF_IR_OP_ALLOCA || WF_IR_OP_##name == WF_IR_OP_CALL_IND \
                            ? 2                                                                                                      \
                            : (uint8_t)((((uint32_t)1 << (nops)) - 1) << 1),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};
_Static_assert(WF_IR_OP_COUNT <= 128, "wf_copy_operands has a place for each operation");

static void wf_copy_renumber(const WfCopy* c)
{
    const WfOptFunc* const fn = &c->out.fn;
    const __m512i low = _mm512_load_si512((const void*)wf_copy_operands);
    const __m512i high = _mm512_load_si512((const void*)(wf_copy_operands + 64));
    const __m512i places = _mm512_broadcast_i32x4(_mm_setr_epi32(1, 2, 4, 8));
    for (uint32_t i = 0; i < fn->inst_count; i += 4)
    {
        const __mmask16 live = wf_copy_lanes(4 * (fn->inst_count - i));
        const __m512i rows = _mm512_maskz_loadu_epi32(live, (const void*)(fn->insts + i));
        // Each row's operation is its first byte.
        const __m512i which = _mm512_shuffle_epi8(_mm512_permutex2var_epi8(low, rows, high), _mm512_setzero_si512());
        const __mmask16 want = _mm512_mask_test_epi32_mask(live, which, places);
        _mm512_mask_storeu_epi32((void*)(fn->insts + i), live, wf_copy_numbers(c, rows, want));
    }
    wf_copy_renumber_words(c, fn->phi_args, fn->phi_arg_count, 0xFFFF);
    wf_copy_renumber_words(c, fn->call_args, fn->call_arg_count, 0xFFFF);
    _Static_assert(sizeof(WfOptHomeWrite) == 8 && offsetof(WfOptHomeWrite, val) == 4, "every other word of the home writes is a value");
    wf_copy_renumber_words(c, (uint32_t*)fn->home_writes, 2 * fn->home_write_count, 0xAAAA);
}

// Makes room for a copy of C's source with ROWS more rows, BLOCKS more blocks and HOMES more homes, each of which every block may write. The
// copy has no rows yet, and all else.
static bool wf_copy_room(WfOptIrArena* arena, WfCopy* c, uint32_t rows, uint32_t blocks, uint32_t homes)
{
    const WfOptFunc* const src = c->src;
    WfOptFunc* const fn = &c->out.fn;
    *fn = *src;
    fn->inst_count = 0;
    fn->inst_cap = src->inst_count + rows;
    fn->block_cap = src->block_count + blocks;
    fn->home_cap = src->home_count + homes;
    fn->home_write_cap = src->home_write_count + homes * (src->block_count + blocks) + blocks * src->home_count;
    fn->blocks = wf_opt_ir_arena_alloc(arena, (size_t)fn->block_cap * sizeof(*fn->blocks), 64);
    fn->insts = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_cap * sizeof(*fn->insts), 64);
    fn->aux = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_cap * sizeof(*fn->aux), 64);
    fn->phi_args = wf_opt_ir_arena_alloc(arena, ((size_t)src->phi_arg_count + 1) * sizeof(*fn->phi_args), 64);
    fn->call_args = wf_opt_ir_arena_alloc(arena, ((size_t)src->call_arg_count + 1) * sizeof(*fn->call_args), 64);
    fn->home_writes = wf_opt_ir_arena_alloc(arena, ((size_t)fn->home_write_cap + 1) * sizeof(*fn->home_writes), 64);
    c->map = wf_opt_ir_arena_alloc(arena, ((size_t)src->inst_count + 1) * sizeof(*c->map), 64);
    const bool ok = fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->phi_args != NULL && fn->call_args != NULL && fn->home_writes != NULL && c->map != NULL;
    if (ok)
    {
        memcpy(fn->blocks, src->blocks, (size_t)src->block_count * sizeof(*fn->blocks));
        memcpy(fn->phi_args, src->phi_args, (size_t)src->phi_arg_count * sizeof(*fn->phi_args));
        memcpy(fn->call_args, src->call_args, (size_t)src->call_arg_count * sizeof(*fn->call_args));
        memcpy(fn->home_writes, src->home_writes, (size_t)src->home_write_count * sizeof(*fn->home_writes));
    }
    return ok;
}

// Puts the finished copy in FN's place, and returns FN as it was, or NULL if the copy or ARENA is full.
static WfOptFunc* wf_copy_take(WfOptIrArena* arena, WfCopy* c, WfOptFunc* fn)
{
    WfOptFunc* const saved = c->out.full ? NULL : (WfOptFunc*)wf_opt_ir_arena_alloc(arena, sizeof(*saved), 64);
    if (saved != NULL)
    {
        wf_copy_renumber(c);
        *saved = *fn;
        *fn = c->out.fn;
    }
    return saved;
}
