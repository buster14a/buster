// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Non-escaping scalar and small-union promotion pass (#5759).
// Promotes static <= 16-byte bb0 allocas and late-alloca scalar sub-objects whose addresses never escape
// into SSA values (zero homes for single-block and dominating-def scalars; Homes-IR homes for cross-block
// mutable scalars), rewriting loads/stores in place with zero instruction-array copies.
#pragma once

#if defined(__clang__) && defined(__x86_64__) && defined(__ELF__)
#define BUSTER_WF_PROMO_SCAL_COLD __attribute__((noinline, cold, minsize, aligned(16), section(".wf_opt_promo_s")))
#define BUSTER_WF_PROMO_SCAL_WARM __attribute__((noinline, cold, minsize, section(".wf_opt_promo_s")))
#define BUSTER_WF_PROMO_SCAL_OZ __attribute__((noinline, cold, minsize, section(".wf_opt_promo_s")))
#elif defined(__GNUC__) && defined(__x86_64__) && defined(__ELF__)
#define BUSTER_WF_PROMO_SCAL_COLD __attribute__((noinline, cold, aligned(16), section(".wf_opt_promo_s")))
#define BUSTER_WF_PROMO_SCAL_WARM __attribute__((noinline, section(".wf_opt_promo_s")))
#define BUSTER_WF_PROMO_SCAL_OZ __attribute__((noinline, section(".wf_opt_promo_s")))
#else
#define BUSTER_WF_PROMO_SCAL_COLD __attribute__((noinline))
#define BUSTER_WF_PROMO_SCAL_WARM __attribute__((noinline))
#define BUSTER_WF_PROMO_SCAL_OZ __attribute__((noinline))
#endif

_Static_assert(WF_IR_TY_COUNT <= 32u, "compact uint32_t ty_masks assumes <= 32 IR types");
_Static_assert(WF_IR_OP_COUNT <= 128u, "wf_promo_op_rm_nibble LUT assumes <= 128 opcodes");

// 4-bit operand remap nibble per IR opcode (bit 1 = op0, bit 2 = op1, bit 3 = op2); zero-padded to 128 bytes.
static _Alignas(64) const uint8_t wf_promo_op_rm_nibble[128] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits)                                                      \
    [WF_IR_OP_##name] = (uint8_t)(WF_IR_OP_##name == WF_IR_OP_PHI2                                             \
                                      ? 0x6u                                                                   \
                                      : (WF_IR_OP_##name == WF_IR_OP_CALL_IND                                  \
                                             ? 0x2u                                                            \
                                             : ((((uint32_t)(traits) & WF_IR_TR_REMAP_OP0) != 0u ? 0x2u : 0u) | \
                                                (((uint32_t)(traits) & WF_IR_TR_REMAP_OP12) != 0u ? 0xCu : 0u)))),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static inline uint8_t wf_promo_val_ty(const WfOptFunc* fn, uint32_t v)
{
    return v < fn->inst_count                  ? fn->insts[v].ty
           : v < fn->inst_count + fn->home_count ? fn->home_tys[v - fn->inst_count]
                                                 : (uint8_t)WF_IR_TY_VOID;
}

static inline int32_t wf_promo_bsearch_late_sub(const uint32_t* offs, uint32_t n, uint64_t off64)
{
    int32_t found = -1;
    if (n != 0u && off64 <= UINT32_MAX)
    {
        const uint32_t target = (uint32_t)off64;
        uint32_t lo = 0u;
        uint32_t hi = n;
        while (lo + 1u < hi)
        {
            const uint32_t mid = lo + ((hi - lo) >> 1);
            if (offs[mid] <= target)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        if (offs[lo] <= target)
        {
            found = (int32_t)lo;
        }
    }
    return found;
}

// Proves def_bb strictly dominates use_bb with def_bb < use_bb (O(1) for bb0 and 1-pred chains, bounded 32-node
// backward barrier BFS for diamonds/loops; zero allocation, one return).
static BUSTER_WF_PROMO_SCAL_WARM bool wf_promo_dom_bounded(const WfOptBlock* blocks, const uint32_t* preds, uint32_t def_bb, uint32_t use_bb)
{
    bool ok = false;
    if (def_bb == 0u)
    {
        ok = use_bb > 0u;
    }
    else if (use_bb > def_bb)
    {
        uint32_t cur = use_bb;
        uint32_t hops = 0u;
        while (cur > def_bb && blocks[cur].pred_count == 1u && hops < 32u)
        {
            const uint32_t p = preds[blocks[cur].pred_off];
            if (p >= cur)
            {
                break;
            }
            cur = p;
            hops += 1u;
        }
        if (cur == def_bb)
        {
            ok = true;
        }
        else if (cur > def_bb && blocks[cur].pred_count > 1u && blocks[cur].pred_count <= 8u)
        {
            uint32_t wl[12];
            uint32_t seen[12];
            uint32_t sp = 1u;
            uint32_t seen_cnt = 1u;
            bool failed = false;
            bool hit_def = false;
            wl[0] = cur;
            seen[0] = cur;
            while (sp != 0u && !failed)
            {
                sp -= 1u;
                const uint32_t u = wl[sp];
                const uint32_t poff = blocks[u].pred_off;
                const uint32_t pcnt = blocks[u].pred_count;
                if (pcnt == 0u || pcnt > 8u)
                {
                    failed = true;
                }
                for (uint32_t k = 0u; k < pcnt && !failed; k += 1u)
                {
                    const uint32_t p = preds[poff + k];
                    if (p == def_bb)
                    {
                        hit_def = true;
                    }
                    else if (p < def_bb)
                    {
                        failed = true;
                    }
                    else
                    {
                        bool dup = false;
                        for (uint32_t s = 0u; s < seen_cnt && !dup; s += 1u)
                        {
                            dup = seen[s] == p;
                        }
                        if (!dup)
                        {
                            if (seen_cnt < 12u)
                            {
                                seen[seen_cnt++] = p;
                                wl[sp++] = p;
                            }
                            else
                            {
                                failed = true;
                            }
                        }
                    }
                }
            }
            ok = !failed && hit_def;
        }
    }
    return ok;
}

static inline int32_t wf_promo_bsearch_cand(const uint32_t* cand_iid, uint32_t cand_count, uint32_t v)
{
    uint32_t lo = 0u;
    uint32_t hi = cand_count;
    int32_t found = -1;
    while (lo < hi && found < 0)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        if (cand_iid[mid] == v)
        {
            found = (int32_t)mid;
        }
        else if (cand_iid[mid] < v)
        {
            lo = mid + 1u;
        }
        else
        {
            hi = mid;
        }
    }
    return found;
}


// AVX-512 16-wide range filter killing bb0 alloca candidates directly appearing in call_args / phi_args.
static BUSTER_WF_PROMO_SCAL_WARM uint64_t wf_promo_prefilter_kill_u32(const uint32_t* arr, uint32_t n, const uint32_t* cand_iid,
                                            uint32_t cand_count, const int8_t* lut, uint32_t min_a, uint32_t span,
                                            uint64_t alive_mask)
{
    const __m512i v_min = _mm512_set1_epi32((int)min_a);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    uint32_t i = 0u;
    for (; i + 16u <= n && alive_mask != 0u; i += 16u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(arr + i));
        uint32_t m = (uint32_t)_mm512_mask_cmple_epu32_mask((__mmask16)0xFFFFu, _mm512_sub_epi32(v, v_min), v_span);
        while (m != 0u)
        {
            const uint32_t lane = (uint32_t)_tzcnt_u32(m);
            const uint32_t val = arr[i + lane];
            const int32_t idx = lut != NULL ? (int32_t)lut[val - min_a] : wf_promo_bsearch_cand(cand_iid, cand_count, val);
            if (idx >= 0)
            {
                alive_mask &= ~(UINT64_C(1) << (uint32_t)idx);
            }
            m = _blsr_u32(m);
        }
    }
    for (; i < n && alive_mask != 0u; i += 1u)
    {
        const uint32_t val = arr[i];
        if (val >= min_a && val - min_a <= span)
        {
            const int32_t idx = lut != NULL ? (int32_t)lut[val - min_a] : wf_promo_bsearch_cand(cand_iid, cand_count, val);
            if (idx >= 0)
            {
                alive_mask &= ~(UINT64_C(1) << (uint32_t)idx);
            }
        }
    }
    return alive_mask;
}

// AVX-512 8-wide range filter killing bb0 alloca candidates directly appearing in home_writes[].val.
static BUSTER_WF_PROMO_SCAL_WARM uint64_t wf_promo_prefilter_kill_hw(const WfOptHomeWrite* hw, uint32_t n, const uint32_t* cand_iid,
                                           uint32_t cand_count, const int8_t* lut, uint32_t min_a, uint32_t span,
                                           uint64_t alive_mask)
{
    const __m512i v_min = _mm512_set1_epi32((int)min_a);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    uint32_t i = 0u;
    for (; i + 8u <= n && alive_mask != 0u; i += 8u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(hw + i));
        uint32_t m = (uint32_t)_mm512_mask_cmple_epu32_mask((__mmask16)0xAAAAu, _mm512_sub_epi32(v, v_min), v_span);
        while (m != 0u)
        {
            const uint32_t lane = (uint32_t)_tzcnt_u32(m) >> 1;
            const uint32_t val = hw[i + lane].val;
            const int32_t idx = lut != NULL ? (int32_t)lut[val - min_a] : wf_promo_bsearch_cand(cand_iid, cand_count, val);
            if (idx >= 0)
            {
                alive_mask &= ~(UINT64_C(1) << (uint32_t)idx);
            }
            m = _blsr_u32(m);
        }
    }
    for (; i < n && alive_mask != 0u; i += 1u)
    {
        const uint32_t val = hw[i].val;
        if (val >= min_a && val - min_a <= span)
        {
            const int32_t idx = lut != NULL ? (int32_t)lut[val - min_a] : wf_promo_bsearch_cand(cand_iid, cand_count, val);
            if (idx >= 0)
            {
                alive_mask &= ~(UINT64_C(1) << (uint32_t)idx);
            }
        }
    }
    return alive_mask;
}


static BUSTER_WF_PROMO_SCAL_WARM bool wf_promo_types_compat(uint32_t ty_mask, uint32_t width)
{
    bool ok = true;
    if (ty_mask != 0u)
    {
        if (ty_mask == (UINT32_C(1) << WF_IR_TY_I1))
        {
            ok = width == 1u;
        }
        else if (ty_mask == (UINT32_C(1) << WF_IR_TY_F80) || ty_mask == (UINT32_C(1) << WF_IR_TY_I128))
        {
            ok = width == 16u;
        }
        else if ((ty_mask & ((UINT32_C(1) << WF_IR_TY_I1) | (UINT32_C(1) << WF_IR_TY_F80) |
                             (UINT32_C(1) << WF_IR_TY_I128))) != 0u)
        {
            ok = false;
        }
        else
        {
            uint32_t m = ty_mask;
            while (m != 0u && ok)
            {
                const uint8_t ty = (uint8_t)_tzcnt_u32(m);
                ok = !wf_ir_type_is_mask(ty) && wf_ir_type_bytes(ty) == width;
                m = _blsr_u32(m);
            }
        }
    }
    return ok;
}


static BUSTER_WF_PROMO_SCAL_WARM uint8_t wf_promo_canon_ty(uint32_t ty_mask, uint32_t width)
{
    uint8_t ty = WF_IR_TY_VOID;
    if (ty_mask != 0u)
    {
        if ((ty_mask & (ty_mask - 1u)) == 0u)
        {
            ty = (uint8_t)_tzcnt_u32(ty_mask);
        }
        else if (width == 8u)
        {
            ty = (ty_mask & (UINT32_C(1) << WF_IR_TY_I64)) != 0u   ? (uint8_t)WF_IR_TY_I64
                 : (ty_mask & (UINT32_C(1) << WF_IR_TY_PTR)) != 0u ? (uint8_t)WF_IR_TY_PTR
                                                                   : (uint8_t)WF_IR_TY_F64;
        }
        else if (width == 4u)
        {
            ty = (ty_mask & (UINT32_C(1) << WF_IR_TY_I32)) != 0u ? (uint8_t)WF_IR_TY_I32 : (uint8_t)WF_IR_TY_F32;
        }
        else if (width == 16u)
        {
            ty = (ty_mask & (UINT32_C(1) << WF_IR_TY_V128)) != 0u ? (uint8_t)WF_IR_TY_V128 : (uint8_t)WF_IR_TY_I128;
        }
        else
        {
            ty = (uint8_t)_tzcnt_u32(ty_mask);
        }
    }
    else
    {
        ty = width == 16u ? (uint8_t)WF_IR_TY_V128 : wf_promo_int_ty_for_bytes(width);
    }
    return ty;
}

static inline bool wf_promo_size_ok(uint32_t sz)
{
    return sz >= 1u && sz <= 16u && (sz & (sz - 1u)) == 0u;
}

typedef struct WfPromoScalHit WfPromoScalHit;
struct WfPromoScalHit
{
    uint32_t id;
    uint16_t obj;
    uint8_t is_store;
    uint8_t ty;
};

typedef struct WfPromoScalHw WfPromoScalHw;
struct WfPromoScalHw
{
    uint32_t bb;
    uint32_t home;
    uint32_t val;
};

static inline __attribute__((always_inline)) uint32_t wf_promo_scal_find_bb(const WfOptBlock* blocks, uint32_t nb,
                                                                            uint32_t cur_b, uint32_t id)
{
    uint32_t res = cur_b;
    if (id >= blocks[cur_b].inst_off + blocks[cur_b].inst_count && cur_b + 1u < nb)
    {
        if (id < blocks[cur_b + 1u].inst_off + blocks[cur_b + 1u].inst_count)
        {
            res = cur_b + 1u;
        }
        else
        {
            uint32_t lo = cur_b + 1u;
            uint32_t hi = nb - 1u;
            while (lo < hi)
            {
                const uint32_t mid = lo + ((hi - lo) >> 1);
                if (blocks[mid].inst_off + blocks[mid].inst_count <= id)
                {
                    lo = mid + 1u;
                }
                else
                {
                    hi = mid;
                }
            }
            res = lo;
        }
    }
    return res;
}

static inline __attribute__((always_inline)) int32_t wf_promo_scal_ptr_lookup(uint32_t val, const uint32_t* ptr_iids,
                                                                              const uint8_t* ptr_objs, uint32_t nptrs,
                                                                              const uint8_t* lut, uint32_t min_p,
                                                                              uint32_t span_p)
{
    int32_t found = -1;
    if ((uint32_t)(val - min_p) <= span_p)
    {
        if (lut != NULL)
        {
            const uint8_t v = lut[val - min_p];
            if (v != 255u)
            {
                found = (int32_t)v;
            }
        }
        else if (nptrs <= 4u)
        {
            for (uint32_t k = 0u; k < nptrs; k += 1u)
            {
                if (ptr_iids[k] == val)
                {
                    found = (int32_t)ptr_objs[k];
                }
            }
        }
        else
        {
            uint32_t lo = 0u;
            uint32_t hi = nptrs;
            while (lo + 1u < hi)
            {
                const uint32_t mid = lo + ((hi - lo) >> 1);
                if (ptr_iids[mid] <= val)
                {
                    lo = mid;
                }
                else
                {
                    hi = mid;
                }
            }
            if (ptr_iids[lo] == val)
            {
                found = (int32_t)ptr_objs[lo];
            }
        }
    }
    return found;
}

static BUSTER_WF_PROMO_SCAL_WARM void wf_promo_scal_kill_ptrs_u32(const uint32_t* arr, uint32_t n, const uint32_t* ptr_iids,
                                                             const uint8_t* ptr_objs, uint32_t nptrs,
                                                             const uint8_t* lut, uint32_t min_p, uint32_t span_p,
                                                             uint8_t* obj_alive, uint32_t* alive_count)
{
    uint32_t i = 0u;
    if (nptrs == 1u)
    {
        const __m512i vp0 = _mm512_set1_epi32((int)ptr_iids[0]);
        for (; i + 16u <= n && *alive_count != 0u; i += 16u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(arr + i));
            if (BUSTER_UNLIKELY(_mm512_cmpeq_epi32_mask(v, vp0) != 0u))
            {
                const uint8_t obj = ptr_objs[0];
                if (obj_alive[obj] != 0u)
                {
                    obj_alive[obj] = 0u;
                    *alive_count -= 1u;
                }
            }
        }
    }
    else if (nptrs <= 4u)
    {
        const __m512i vp0 = _mm512_set1_epi32((int)ptr_iids[0]);
        const __m512i vp1 = _mm512_set1_epi32((int)ptr_iids[1]);
        const __m512i vp2 = _mm512_set1_epi32((int)ptr_iids[nptrs > 2u ? 2u : 1u]);
        const __m512i vp3 = _mm512_set1_epi32((int)ptr_iids[nptrs > 3u ? 3u : (nptrs - 1u)]);
        for (; i + 16u <= n && *alive_count != 0u; i += 16u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(arr + i));
            uint32_t m = (uint32_t)(_mm512_cmpeq_epi32_mask(v, vp0) | _mm512_cmpeq_epi32_mask(v, vp1) |
                                    _mm512_cmpeq_epi32_mask(v, vp2) | _mm512_cmpeq_epi32_mask(v, vp3));
            while (m != 0u)
            {
                const uint32_t lane = (uint32_t)_tzcnt_u32(m);
                m = _blsr_u32(m);
                const int32_t obj =
                    wf_promo_scal_ptr_lookup(arr[i + lane], ptr_iids, ptr_objs, nptrs, lut, min_p, span_p);
                if (obj >= 0 && obj_alive[obj] != 0u)
                {
                    obj_alive[obj] = 0u;
                    *alive_count -= 1u;
                }
            }
        }
    }
    else
    {
        const __m512i v_min = _mm512_set1_epi32((int)min_p);
        const __m512i v_span = _mm512_set1_epi32((int)span_p);
        for (; i + 16u <= n && *alive_count != 0u; i += 16u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(arr + i));
            uint32_t m =
                (uint32_t)_mm512_mask_cmple_epu32_mask((__mmask16)0xFFFFu, _mm512_sub_epi32(v, v_min), v_span);
            while (m != 0u)
            {
                const uint32_t lane = (uint32_t)_tzcnt_u32(m);
                m = _blsr_u32(m);
                const int32_t obj =
                    wf_promo_scal_ptr_lookup(arr[i + lane], ptr_iids, ptr_objs, nptrs, lut, min_p, span_p);
                if (obj >= 0 && obj_alive[obj] != 0u)
                {
                    obj_alive[obj] = 0u;
                    *alive_count -= 1u;
                }
            }
        }
    }
    for (; i < n && *alive_count != 0u; i += 1u)
    {
        const int32_t obj = wf_promo_scal_ptr_lookup(arr[i], ptr_iids, ptr_objs, nptrs, lut, min_p, span_p);
        if (obj >= 0 && obj_alive[obj] != 0u)
        {
            obj_alive[obj] = 0u;
            *alive_count -= 1u;
        }
    }
}

static BUSTER_WF_PROMO_SCAL_WARM void wf_promo_scal_kill_ptrs_hw(const WfOptHomeWrite* hw, uint32_t n,
                                                            const uint32_t* ptr_iids, const uint8_t* ptr_objs,
                                                            uint32_t nptrs, const uint8_t* lut, uint32_t min_p,
                                                            uint32_t span_p, uint8_t* obj_alive, uint32_t* alive_count)
{
    uint32_t i = 0u;
    if (nptrs == 1u)
    {
        const __m512i vp0 = _mm512_set1_epi32((int)ptr_iids[0]);
        for (; i + 8u <= n && *alive_count != 0u; i += 8u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(hw + i));
            if (BUSTER_UNLIKELY(_mm512_mask_cmpeq_epi32_mask((__mmask16)0xAAAAu, v, vp0) != 0u))
            {
                const uint8_t obj = ptr_objs[0];
                if (obj_alive[obj] != 0u)
                {
                    obj_alive[obj] = 0u;
                    *alive_count -= 1u;
                }
            }
        }
    }
    else if (nptrs <= 4u)
    {
        const __m512i vp0 = _mm512_set1_epi32((int)ptr_iids[0]);
        const __m512i vp1 = _mm512_set1_epi32((int)ptr_iids[1]);
        const __m512i vp2 = _mm512_set1_epi32((int)ptr_iids[nptrs > 2u ? 2u : 1u]);
        const __m512i vp3 = _mm512_set1_epi32((int)ptr_iids[nptrs > 3u ? 3u : (nptrs - 1u)]);
        for (; i + 8u <= n && *alive_count != 0u; i += 8u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(hw + i));
            uint32_t m = (uint32_t)(_mm512_mask_cmpeq_epi32_mask((__mmask16)0xAAAAu, v, vp0) |
                                    _mm512_mask_cmpeq_epi32_mask((__mmask16)0xAAAAu, v, vp1) |
                                    _mm512_mask_cmpeq_epi32_mask((__mmask16)0xAAAAu, v, vp2) |
                                    _mm512_mask_cmpeq_epi32_mask((__mmask16)0xAAAAu, v, vp3));
            while (m != 0u)
            {
                const uint32_t lane = (uint32_t)_tzcnt_u32(m) >> 1;
                m = _blsr_u32(m);
                const int32_t obj =
                    wf_promo_scal_ptr_lookup(hw[i + lane].val, ptr_iids, ptr_objs, nptrs, lut, min_p, span_p);
                if (obj >= 0 && obj_alive[obj] != 0u)
                {
                    obj_alive[obj] = 0u;
                    *alive_count -= 1u;
                }
            }
        }
    }
    else
    {
        const __m512i v_min = _mm512_set1_epi32((int)min_p);
        const __m512i v_span = _mm512_set1_epi32((int)span_p);
        for (; i + 8u <= n && *alive_count != 0u; i += 8u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(hw + i));
            uint32_t m =
                (uint32_t)_mm512_mask_cmple_epu32_mask((__mmask16)0xAAAAu, _mm512_sub_epi32(v, v_min), v_span);
            while (m != 0u)
            {
                const uint32_t lane = (uint32_t)_tzcnt_u32(m) >> 1;
                m = _blsr_u32(m);
                const int32_t obj =
                    wf_promo_scal_ptr_lookup(hw[i + lane].val, ptr_iids, ptr_objs, nptrs, lut, min_p, span_p);
                if (obj >= 0 && obj_alive[obj] != 0u)
                {
                    obj_alive[obj] = 0u;
                    *alive_count -= 1u;
                }
            }
        }
    }
    for (; i < n && *alive_count != 0u; i += 1u)
    {
        const int32_t obj = wf_promo_scal_ptr_lookup(hw[i].val, ptr_iids, ptr_objs, nptrs, lut, min_p, span_p);
        if (obj >= 0 && obj_alive[obj] != 0u)
        {
            obj_alive[obj] = 0u;
            *alive_count -= 1u;
        }
    }
}

typedef struct WfPromoScalScanCtx WfPromoScalScanCtx;
struct WfPromoScalScanCtx
{
    const WfOptFunc* fn;
    const uint32_t* ptr_iids;
    const uint8_t* ptr_objs;
    const uint8_t* lut;
    const uint8_t* obj_sz;
    uint8_t* obj_alive;
    WfPromoScalHit* hits;
    WfOptIrArena* scratch;
    uint32_t nptrs;
    uint32_t min_p;
    uint32_t span_p;
    uint32_t late_id;
    uint32_t alive_count;
    uint32_t hit_cnt;
    uint32_t hit_cap;
    bool is_union;
    bool hits_on_stack;
    bool fallback;
};

static BUSTER_WF_PROMO_SCAL_OZ void wf_promo_scal_handle_mask(WfPromoScalScanCtx* sc, uint32_t base_i, uint32_t mask)
{
    const WfOptFunc* const fn = sc->fn;
    const WfOptInst* const insts = fn->insts;
    const uint32_t old_ni = fn->inst_count;
    while (mask != 0u && !sc->fallback && sc->alive_count != 0u)
    {
        const uint32_t bit = (uint32_t)_tzcnt_u32(mask);
        mask = _blsr_u32(mask);
        const uint32_t id = base_i + (bit >> 2);
        const uint32_t fld = bit & 3u;
        const WfOptInst in = insts[id];
        const uint8_t nib = wf_promo_op_rm_nibble[in.op < WF_IR_OP_COUNT ? in.op : 0u];
        if ((nib & (1u << fld)) == 0u)
        {
            continue;
        }
        const uint32_t val = fld == 1u ? in.op0 : (fld == 2u ? in.op1 : in.op2);
        if (val == sc->late_id && in.op == WF_IR_OP_PTRADD && fld == 1u)
        {
            continue;
        }
        const int32_t obj =
            wf_promo_scal_ptr_lookup(val, sc->ptr_iids, sc->ptr_objs, sc->nptrs, sc->lut, sc->min_p, sc->span_p);
        if (obj < 0 || sc->obj_alive[obj] == 0u)
        {
            continue;
        }
        const uint32_t osz = sc->obj_sz[obj];
        const bool plain = (in.flags & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK)) == 0u;
        if (in.op == WF_IR_OP_LOAD && fld == 1u && plain && !wf_ir_type_is_mask(in.ty) &&
            wf_ir_type_bytes(in.ty) == osz)
        {
            if (sc->hit_cnt >= sc->hit_cap)
            {
                if (sc->hits_on_stack)
                {
                    const uint32_t new_cap = 16384u;
                    WfPromoScalHit* const grown = (WfPromoScalHit*)wf_opt_ir_arena_alloc(
                        sc->scratch, (size_t)new_cap * sizeof(WfPromoScalHit), 64u);
                    if (grown != NULL)
                    {
                        memcpy(grown, sc->hits, (size_t)sc->hit_cnt * sizeof(WfPromoScalHit));
                        sc->hits = grown;
                        sc->hit_cap = new_cap;
                        sc->hits_on_stack = false;
                    }
                    else
                    {
                        sc->fallback = true;
                    }
                }
                else
                {
                    sc->fallback = true;
                }
            }
            if (!sc->fallback)
            {
                sc->hits[sc->hit_cnt++] = (WfPromoScalHit){
                    .id = id,
                    .obj = (uint16_t)obj,
                    .is_store = 0u,
                    .ty = in.ty,
                };
            }
        }
        else if (in.op == WF_IR_OP_STORE && fld == 1u && in.op1 != val && plain)
        {
            const uint8_t vty = wf_promo_val_ty(fn, in.op1);
            if (!wf_ir_type_is_mask(vty) && wf_ir_type_bytes(vty) == osz)
            {
                if (in.op1 > id && in.op1 < old_ni)
                {
                    sc->fallback = true;
                }
                else
                {
                    if (sc->hit_cnt >= sc->hit_cap)
                    {
                        if (sc->hits_on_stack)
                        {
                            const uint32_t new_cap = 16384u;
                            WfPromoScalHit* const grown = (WfPromoScalHit*)wf_opt_ir_arena_alloc(
                                sc->scratch, (size_t)new_cap * sizeof(WfPromoScalHit), 64u);
                            if (grown != NULL)
                            {
                                memcpy(grown, sc->hits, (size_t)sc->hit_cnt * sizeof(WfPromoScalHit));
                                sc->hits = grown;
                                sc->hit_cap = new_cap;
                                sc->hits_on_stack = false;
                            }
                            else
                            {
                                sc->fallback = true;
                            }
                        }
                        else
                        {
                            sc->fallback = true;
                        }
                    }
                    if (!sc->fallback)
                    {
                        sc->hits[sc->hit_cnt++] = (WfPromoScalHit){
                            .id = id,
                            .obj = (uint16_t)obj,
                            .is_store = 1u,
                            .ty = vty,
                        };
                    }
                }
            }
            else if (sc->is_union)
            {
                sc->fallback = true;
            }
            else
            {
                sc->obj_alive[obj] = 0u;
                sc->alive_count -= 1u;
            }
        }
        else if (sc->is_union && (in.op == WF_IR_OP_LOAD || in.op == WF_IR_OP_STORE || in.op == WF_IR_OP_MEMSET ||
                                  in.op == WF_IR_OP_MEMCPY || in.op == WF_IR_OP_AGG_LOAD ||
                                  in.op == WF_IR_OP_AGG_STORE))
        {
            sc->fallback = true;
        }
        else
        {
            sc->obj_alive[obj] = 0u;
            sc->alive_count -= 1u;
        }
    }
}

static BUSTER_WF_PROMO_SCAL_WARM void wf_promo_scal_scan_ptrs_avx512(WfPromoScalScanCtx* sc)
{
    const WfOptInst* const insts = sc->fn->insts;
    const uint32_t old_ni = sc->fn->inst_count;
    const uint32_t nptrs = sc->nptrs;
    const uint32_t* const ptr_iids = sc->ptr_iids;
    const uint32_t min_p = sc->min_p;
    const uint32_t span_p = sc->span_p;
    uint32_t i = 0u;
    if (nptrs == 1u)
    {
        const __m512i vp0 = _mm512_set1_epi32((int)ptr_iids[0]);
        for (; i + 16u <= old_ni && !sc->fallback && sc->alive_count != 0u; i += 16u)
        {
            const __m512i v0 = _mm512_loadu_si512((const void*)(insts + i));
            const __m512i v1 = _mm512_loadu_si512((const void*)(insts + i + 4u));
            const __m512i v2 = _mm512_loadu_si512((const void*)(insts + i + 8u));
            const __m512i v3 = _mm512_loadu_si512((const void*)(insts + i + 12u));
            const uint32_t m0 = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v0, vp0);
            const uint32_t m1 = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v1, vp0);
            const uint32_t m2 = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v2, vp0);
            const uint32_t m3 = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v3, vp0);
            if (BUSTER_UNLIKELY((m0 | m1 | m2 | m3) != 0u))
            {
                if (m0 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i, m0);
                }
                if (m1 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i + 4u, m1);
                }
                if (m2 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i + 8u, m2);
                }
                if (m3 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i + 12u, m3);
                }
            }
        }
    }
    else if (nptrs == 2u)
    {
        const __m512i vp0 = _mm512_set1_epi32((int)ptr_iids[0]);
        const __m512i vp1 = _mm512_set1_epi32((int)ptr_iids[1]);
        for (; i + 16u <= old_ni && !sc->fallback && sc->alive_count != 0u; i += 16u)
        {
            const __m512i v0 = _mm512_loadu_si512((const void*)(insts + i));
            const __m512i v1 = _mm512_loadu_si512((const void*)(insts + i + 4u));
            const __m512i v2 = _mm512_loadu_si512((const void*)(insts + i + 8u));
            const __m512i v3 = _mm512_loadu_si512((const void*)(insts + i + 12u));
            const uint32_t m0 = (uint32_t)(_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v0, vp0) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v0, vp1));
            const uint32_t m1 = (uint32_t)(_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v1, vp0) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v1, vp1));
            const uint32_t m2 = (uint32_t)(_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v2, vp0) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v2, vp1));
            const uint32_t m3 = (uint32_t)(_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v3, vp0) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v3, vp1));
            if (BUSTER_UNLIKELY((m0 | m1 | m2 | m3) != 0u))
            {
                if (m0 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i, m0);
                }
                if (m1 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i + 4u, m1);
                }
                if (m2 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i + 8u, m2);
                }
                if (m3 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i + 12u, m3);
                }
            }
        }
    }
    else if (nptrs <= 4u)
    {
        const __m512i vp0 = _mm512_set1_epi32((int)ptr_iids[0]);
        const __m512i vp1 = _mm512_set1_epi32((int)ptr_iids[1]);
        const __m512i vp2 = _mm512_set1_epi32((int)ptr_iids[2]);
        const __m512i vp3 = _mm512_set1_epi32((int)ptr_iids[nptrs == 4u ? 3u : 2u]);
        for (; i + 8u <= old_ni && !sc->fallback && sc->alive_count != 0u; i += 8u)
        {
            const __m512i v0 = _mm512_loadu_si512((const void*)(insts + i));
            const __m512i v1 = _mm512_loadu_si512((const void*)(insts + i + 4u));
            const uint32_t m0 = (uint32_t)(_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v0, vp0) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v0, vp1) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v0, vp2) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v0, vp3));
            const uint32_t m1 = (uint32_t)(_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v1, vp0) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v1, vp1) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v1, vp2) |
                                           _mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v1, vp3));
            if (BUSTER_UNLIKELY((m0 | m1) != 0u))
            {
                if (m0 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i, m0);
                }
                if (m1 != 0u)
                {
                    wf_promo_scal_handle_mask(sc, i + 4u, m1);
                }
            }
        }
    }
    else
    {
        uint64_t p_bloom[16];
        memset(p_bloom, 0, sizeof(p_bloom));
        const bool exact = span_p < 1024u;
        const uint32_t p_base = exact ? min_p : 0u;
        for (uint32_t k = 0u; k < nptrs; k += 1u)
        {
            const uint32_t bit = exact ? (ptr_iids[k] - p_base) : (ptr_iids[k] & 1023u);
            p_bloom[bit >> 6] |= UINT64_C(1) << (bit & 63u);
        }
        const __m512i v_min = _mm512_set1_epi32((int)min_p);
        const __m512i v_span = _mm512_set1_epi32((int)span_p);
        const __m512i v_base = _mm512_set1_epi32((int)p_base);
        const __m512i v_one = _mm512_set1_epi32(1);
        const __m512i v_7 = _mm512_set1_epi32(7);
        const __m512i v_lo = _mm512_loadu_si512((const void*)p_bloom);
        const __m512i v_hi = _mm512_loadu_si512((const void*)(p_bloom + 8u));
        for (; i + 16u <= old_ni && !sc->fallback && sc->alive_count != 0u; i += 16u)
        {
            const __m512i v0 = _mm512_loadu_si512((const void*)(insts + i));
            const __m512i v1 = _mm512_loadu_si512((const void*)(insts + i + 4u));
            const __m512i v2 = _mm512_loadu_si512((const void*)(insts + i + 8u));
            const __m512i v3 = _mm512_loadu_si512((const void*)(insts + i + 12u));
            const __mmask16 in0 =
                _mm512_mask_cmple_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v0, v_min), v_span);
            const __mmask16 in1 =
                _mm512_mask_cmple_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v1, v_min), v_span);
            const __mmask16 in2 =
                _mm512_mask_cmple_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v2, v_min), v_span);
            const __mmask16 in3 =
                _mm512_mask_cmple_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v3, v_min), v_span);
            if (BUSTER_UNLIKELY((in0 | in1 | in2 | in3) != 0u))
            {
                const __m512i vs[4] = { v0, v1, v2, v3 };
                const __mmask16 ins[4] = { in0, in1, in2, in3 };
                for (uint32_t c = 0u; c < 4u && !sc->fallback && sc->alive_count != 0u; c += 1u)
                {
                    if (ins[c] != 0u)
                    {
                        const __m512i rel = _mm512_sub_epi32(vs[c], v_base);
                        const __m512i bytes = _mm512_permutex2var_epi8(v_lo, _mm512_srli_epi32(rel, 3), v_hi);
                        const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
                        const uint32_t hm = (uint32_t)_mm512_mask_test_epi32_mask(ins[c], bytes, bmsk);
                        if (hm != 0u)
                        {
                            wf_promo_scal_handle_mask(sc, i + (c << 2), hm);
                        }
                    }
                }
            }
        }
    }
    for (; i < old_ni && !sc->fallback && sc->alive_count != 0u; i += 1u)
    {
        const WfOptInst in = insts[i];
        uint32_t sm = 0u;
        if ((uint32_t)(in.op0 - min_p) <= span_p)
        {
            sm |= 2u;
        }
        if ((uint32_t)(in.op1 - min_p) <= span_p)
        {
            sm |= 4u;
        }
        if ((uint32_t)(in.op2 - min_p) <= span_p)
        {
            sm |= 8u;
        }
        if (sm != 0u)
        {
            wf_promo_scal_handle_mask(sc, i, sm);
        }
    }
}

// Fast single-scan, zero-copy, in-place AVX-512 scalar promoter for #5759 scalar_only mode.
// Uses compact stack state (up to 254 objects, growable scratch ptr/hit buffers up to 4096/16384) and zero
// instruction-array copies; rewrites promoted LOADs in-place via canonical same-type WF_IR_OP_BITCAST (or
// copied ICONST) so zero operand-remapping pass is needed.
static BUSTER_WF_PROMO_SCAL_COLD bool wf_opt_promote_scalars_fast(WfOptModule* mod, WfOptFunc* fn, WfOptIrArena* scratch,
                                                           const WfOptSsaBuilder* ssa_hint, uint32_t late_id,
                                                           uint32_t late_small_count, uint64_t late_mask,
                                                           uint32_t cand_count, const uint32_t* stack_iid,
                                                           const uint8_t* stack_sz, uint64_t alive_mask,
                                                           bool allow_union, bool* out_rewrote)
{
    bool ok = true;
    *out_rewrote = false;
    const uint32_t old_ni = fn->inst_count;
    const uint32_t old_nb = fn->block_count;
    const uint32_t old_nh = fn->home_count;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const bool has_late_subs = late_id != none && late_small_count != 0u && ssa_hint != NULL;
    const uint32_t base_nobj =
        stack_iid != NULL ? (uint32_t)__builtin_popcountll(alive_mask) : (cand_count > 64u ? cand_count : 0u);
    const uint32_t nobj = base_nobj + late_small_count;
    if (nobj == 0u || nobj > 254u)
    {
        // Too many or zero candidates.
    }
    else
    {
        bool blocks_seq = true;
        uint32_t expect_off = 0u;
        for (uint32_t b = 0u; b < old_nb; b += 1u)
        {
            if (fn->blocks[b].inst_off != expect_off)
            {
                blocks_seq = false;
                break;
            }
            expect_off += fn->blocks[b].inst_count;
        }
        if (!blocks_seq)
        {
            // Non-sequential block layout.
        }
        else
        {
            const size_t scratch_saved = scratch->used;
            const WfOptInst* const insts = fn->insts;
            const WfOptInstAux* const aux = fn->aux;
            uint32_t obj_iid[256];
            uint8_t obj_sz[256];
            uint8_t obj_alive[256];
            uint32_t stack_ptr_iids[320];
            uint8_t stack_ptr_objs[320];
            uint32_t* ptr_iids = stack_ptr_iids;
            uint8_t* ptr_objs = stack_ptr_objs;
            uint32_t ptr_cap = 320u;
            uint32_t nptrs = 0u;
            uint32_t oi = 0u;
            if (stack_iid != NULL)
            {
                uint64_t m = alive_mask;
                while (m != 0u)
                {
                    const uint32_t k = (uint32_t)_tzcnt_u64(m);
                    m = _blsr_u64(m);
                    obj_iid[oi] = stack_iid[k];
                    obj_sz[oi] = stack_sz[k];
                    obj_alive[oi] = 1u;
                    ptr_iids[nptrs] = stack_iid[k];
                    ptr_objs[nptrs] = (uint8_t)oi;
                    nptrs += 1u;
                    oi += 1u;
                }
            }
            else if (cand_count > 64u)
            {
                const WfOptBlock blk0 = fn->blocks[0];
                const uint32_t b0 = blk0.inst_off;
                const uint32_t b1 = b0 + blk0.inst_count;
                for (uint32_t k = b0; k < b1 && oi < base_nobj; k += 1u)
                {
                    if (k != late_id && insts[k].op == WF_IR_OP_ALLOCA && insts[k].op0 == none)
                    {
                        const uint32_t sz = wf_ir_aux_lo(aux[k].imm_u64);
                        if (wf_promo_size_ok(sz))
                        {
                            obj_iid[oi] = k;
                            obj_sz[oi] = (uint8_t)sz;
                            obj_alive[oi] = 1u;
                            ptr_iids[nptrs] = k;
                            ptr_objs[nptrs] = (uint8_t)oi;
                            nptrs += 1u;
                            oi += 1u;
                        }
                    }
                }
            }
            const uint32_t first_late_obj = oi;
            uint32_t alive_count = oi;
            if (stack_iid == NULL && first_late_obj > 0u)
            {
                const uint32_t bmin = ptr_iids[0];
                const uint32_t bmax = ptr_iids[first_late_obj - 1u];
                const uint32_t bspan = bmax - bmin;
                uint8_t blut_buf[256];
                uint8_t* blut = NULL;
                if (bspan < 256u)
                {
                    memset(blut_buf, 255, (size_t)bspan + 1u);
                    for (uint32_t k = 0u; k < first_late_obj; k += 1u)
                    {
                        blut_buf[ptr_iids[k] - bmin] = (uint8_t)k;
                    }
                    blut = blut_buf;
                }
                if (fn->call_arg_count != 0u)
                {
                    wf_promo_scal_kill_ptrs_u32(fn->call_args, fn->call_arg_count, ptr_iids, ptr_objs, first_late_obj,
                                                blut, bmin, bspan, obj_alive, &alive_count);
                }
                if (alive_count != 0u && fn->phi_arg_count != 0u)
                {
                    wf_promo_scal_kill_ptrs_u32(fn->phi_args, fn->phi_arg_count, ptr_iids, ptr_objs, first_late_obj,
                                                blut, bmin, bspan, obj_alive, &alive_count);
                }
                if (alive_count != 0u && fn->home_write_count != 0u)
                {
                    wf_promo_scal_kill_ptrs_hw(fn->home_writes, fn->home_write_count, ptr_iids, ptr_objs,
                                               first_late_obj, blut, bmin, bspan, obj_alive, &alive_count);
                }
                uint32_t kept = 0u;
                for (uint32_t k = 0u; k < first_late_obj; k += 1u)
                {
                    if (obj_alive[k] != 0u)
                    {
                        ptr_iids[kept] = ptr_iids[k];
                        ptr_objs[kept] = (uint8_t)k;
                        kept += 1u;
                    }
                }
                nptrs = kept;
            }

            int16_t sub_to_obj[64];
            uint32_t stack_lp_iids[256];
            uint8_t stack_lp_objs[256];
            uint32_t* lp_iids = stack_lp_iids;
            uint8_t* lp_objs = stack_lp_objs;
            uint32_t lp_cap = 256u;
            bool lp_on_stack = true;
            uint32_t lp_cnt = 0u;
            bool fallback = false;
            if (has_late_subs)
            {
                const uint32_t lcnt = ssa_hint->late_sub_count;
                for (uint32_t k = 0u; k < lcnt; k += 1u)
                {
                    const uint32_t lsz = ssa_hint->late_sub[64u + k];
                    if (((late_mask >> k) & UINT64_C(1)) != 0u && wf_promo_size_ok(lsz) && oi < nobj)
                    {
                        sub_to_obj[k] = (int16_t)oi;
                        obj_iid[oi] = none;
                        obj_sz[oi] = (uint8_t)lsz;
                        obj_alive[oi] = 1u;
                        alive_count += 1u;
                        oi += 1u;
                    }
                    else
                    {
                        sub_to_obj[k] = -1;
                    }
                }
                if (sub_to_obj[0] >= 0)
                {
                    lp_iids[lp_cnt] = late_id;
                    lp_objs[lp_cnt] = (uint8_t)sub_to_obj[0];
                    lp_cnt += 1u;
                }
                const __m512i v_late = _mm512_set1_epi32((int)late_id);
                uint32_t i = 0u;
                for (; i + 16u <= old_ni && !fallback && alive_count != 0u; i += 16u)
                {
                    const __m512i v0 = _mm512_loadu_si512((const void*)(insts + i));
                    const __m512i v1 = _mm512_loadu_si512((const void*)(insts + i + 4u));
                    const __m512i v2 = _mm512_loadu_si512((const void*)(insts + i + 8u));
                    const __m512i v3 = _mm512_loadu_si512((const void*)(insts + i + 12u));
                    const uint32_t m0 = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v0, v_late);
                    const uint32_t m1 = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v1, v_late);
                    const uint32_t m2 = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v2, v_late);
                    const uint32_t m3 = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0xEEEEu, v3, v_late);
                    if (BUSTER_UNLIKELY((m0 | m1 | m2 | m3) != 0u))
                    {
                        const uint32_t ms[4] = { m0, m1, m2, m3 };
                        for (uint32_t c = 0u; c < 4u && !fallback; c += 1u)
                        {
                            uint32_t mh = ms[c];
                            while (mh != 0u && !fallback)
                            {
                                const uint32_t bit = (uint32_t)_tzcnt_u32(mh);
                                mh = _blsr_u32(mh);
                                const uint32_t id = i + (c << 2) + (bit >> 2);
                                const uint32_t fld = bit & 3u;
                                const WfOptInst in = insts[id];
                                const uint8_t nib = wf_promo_op_rm_nibble[in.op < WF_IR_OP_COUNT ? in.op : 0u];
                                if ((nib & (1u << fld)) == 0u)
                                {
                                    continue;
                                }
                                if (in.op == WF_IR_OP_PTRADD && fld == 1u)
                                {
                                    if (in.op1 < old_ni && insts[in.op1].op == WF_IR_OP_ICONST)
                                    {
                                        const uint64_t off64 = aux[in.op1].imm_u64;
                                        const int32_t s = wf_promo_bsearch_late_sub(ssa_hint->late_sub, lcnt, off64);
                                        if (s >= 0 && off64 <= (uint64_t)ssa_hint->late_sub[s] +
                                                                   (uint64_t)ssa_hint->late_sub[64u + (uint32_t)s])
                                        {
                                            const int32_t aid = (int32_t)sub_to_obj[s];
                                            if (aid >= 0 && obj_alive[aid] != 0u)
                                            {
                                                if (off64 != (uint64_t)ssa_hint->late_sub[s])
                                                {
                                                    obj_alive[aid] = 0u;
                                                    alive_count -= 1u;
                                                }
                                                else
                                                {
                                                    if (lp_cnt >= lp_cap)
                                                    {
                                                        if (lp_on_stack)
                                                        {
                                                            const uint32_t ncap = 4096u;
                                                            uint32_t* const ni = (uint32_t*)wf_opt_ir_arena_alloc(
                                                                scratch, (size_t)ncap * sizeof(uint32_t), 64u);
                                                            uint8_t* const no = (uint8_t*)wf_opt_ir_arena_alloc(
                                                                scratch, (size_t)ncap, 64u);
                                                            if (ni != NULL && no != NULL)
                                                            {
                                                                memcpy(ni, lp_iids, (size_t)lp_cnt * sizeof(uint32_t));
                                                                memcpy(no, lp_objs, (size_t)lp_cnt);
                                                                lp_iids = ni;
                                                                lp_objs = no;
                                                                lp_cap = ncap;
                                                                lp_on_stack = false;
                                                            }
                                                            else
                                                            {
                                                                fallback = true;
                                                            }
                                                        }
                                                        else
                                                        {
                                                            fallback = true;
                                                        }
                                                    }
                                                    if (!fallback)
                                                    {
                                                        lp_iids[lp_cnt] = id;
                                                        lp_objs[lp_cnt] = (uint8_t)aid;
                                                        lp_cnt += 1u;
                                                    }
                                                }
                                            }
                                        }
                                        else
                                        {
                                            for (uint32_t lk = first_late_obj; lk < oi; lk += 1u)
                                            {
                                                if (obj_alive[lk] != 0u)
                                                {
                                                    obj_alive[lk] = 0u;
                                                    alive_count -= 1u;
                                                }
                                            }
                                        }
                                    }
                                    else if (sub_to_obj[0] >= 0 && obj_alive[sub_to_obj[0]] != 0u)
                                    {
                                        obj_alive[sub_to_obj[0]] = 0u;
                                        alive_count -= 1u;
                                    }
                                }
                            }
                        }
                    }
                }
                for (; i < old_ni && !fallback && alive_count != 0u; i += 1u)
                {
                    const WfOptInst in = insts[i];
                    if (in.op == WF_IR_OP_PTRADD && in.op0 == late_id)
                    {
                        if (in.op1 < old_ni && insts[in.op1].op == WF_IR_OP_ICONST)
                        {
                            const uint64_t off64 = aux[in.op1].imm_u64;
                            const int32_t s = wf_promo_bsearch_late_sub(ssa_hint->late_sub, lcnt, off64);
                            if (s >= 0 && off64 <= (uint64_t)ssa_hint->late_sub[s] +
                                                       (uint64_t)ssa_hint->late_sub[64u + (uint32_t)s])
                            {
                                const int32_t aid = (int32_t)sub_to_obj[s];
                                if (aid >= 0 && obj_alive[aid] != 0u)
                                {
                                    if (off64 != (uint64_t)ssa_hint->late_sub[s])
                                    {
                                        obj_alive[aid] = 0u;
                                        alive_count -= 1u;
                                    }
                                    else
                                    {
                                        if (lp_cnt >= lp_cap)
                                        {
                                            if (lp_on_stack)
                                            {
                                                const uint32_t ncap = 4096u;
                                                uint32_t* const ni = (uint32_t*)wf_opt_ir_arena_alloc(
                                                    scratch, (size_t)ncap * sizeof(uint32_t), 64u);
                                                uint8_t* const no =
                                                    (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)ncap, 64u);
                                                if (ni != NULL && no != NULL)
                                                {
                                                    memcpy(ni, lp_iids, (size_t)lp_cnt * sizeof(uint32_t));
                                                    memcpy(no, lp_objs, (size_t)lp_cnt);
                                                    lp_iids = ni;
                                                    lp_objs = no;
                                                    lp_cap = ncap;
                                                    lp_on_stack = false;
                                                }
                                                else
                                                {
                                                    fallback = true;
                                                }
                                            }
                                            else
                                            {
                                                fallback = true;
                                            }
                                        }
                                        if (!fallback)
                                        {
                                            lp_iids[lp_cnt] = i;
                                            lp_objs[lp_cnt] = (uint8_t)aid;
                                            lp_cnt += 1u;
                                        }
                                    }
                                }
                            }
                            else
                            {
                                for (uint32_t lk = first_late_obj; lk < oi; lk += 1u)
                                {
                                    if (obj_alive[lk] != 0u)
                                    {
                                        obj_alive[lk] = 0u;
                                        alive_count -= 1u;
                                    }
                                }
                            }
                        }
                        else if (sub_to_obj[0] >= 0 && obj_alive[sub_to_obj[0]] != 0u)
                        {
                            obj_alive[sub_to_obj[0]] = 0u;
                            alive_count -= 1u;
                        }
                    }
                }
                if (!fallback && lp_cnt > 0u && alive_count != 0u)
                {
                    const uint32_t lp_min = lp_iids[0];
                    const uint32_t lp_max = lp_iids[lp_cnt - 1u];
                    const uint32_t lp_span = lp_max - lp_min;
                    uint8_t lp_lut_buf[256];
                    uint8_t* lp_lut = NULL;
                    if (lp_span < 256u)
                    {
                        memset(lp_lut_buf, 255, (size_t)lp_span + 1u);
                        for (uint32_t k = 0u; k < lp_cnt; k += 1u)
                        {
                            lp_lut_buf[lp_iids[k] - lp_min] = lp_objs[k];
                        }
                        lp_lut = lp_lut_buf;
                    }
                    else if (lp_cnt > 4u && lp_span < 65536u)
                    {
                        uint8_t* const slp = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)lp_span + 1u, 64u);
                        if (slp != NULL)
                        {
                            memset(slp, 255, (size_t)lp_span + 1u);
                            for (uint32_t k = 0u; k < lp_cnt; k += 1u)
                            {
                                slp[lp_iids[k] - lp_min] = lp_objs[k];
                            }
                            lp_lut = slp;
                        }
                    }
                    if (fn->call_arg_count != 0u)
                    {
                        wf_promo_scal_kill_ptrs_u32(fn->call_args, fn->call_arg_count, lp_iids, lp_objs, lp_cnt, lp_lut,
                                                    lp_min, lp_span, obj_alive, &alive_count);
                    }
                    if (alive_count != 0u && fn->phi_arg_count != 0u)
                    {
                        wf_promo_scal_kill_ptrs_u32(fn->phi_args, fn->phi_arg_count, lp_iids, lp_objs, lp_cnt, lp_lut,
                                                    lp_min, lp_span, obj_alive, &alive_count);
                    }
                    if (alive_count != 0u && fn->home_write_count != 0u)
                    {
                        wf_promo_scal_kill_ptrs_hw(fn->home_writes, fn->home_write_count, lp_iids, lp_objs, lp_cnt,
                                                   lp_lut, lp_min, lp_span, obj_alive, &alive_count);
                    }
                    if (nptrs + lp_cnt > ptr_cap)
                    {
                        const uint32_t ncap = nptrs + lp_cnt;
                        uint32_t* const ni =
                            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)ncap * sizeof(uint32_t), 64u);
                        uint8_t* const no = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)ncap, 64u);
                        if (ni != NULL && no != NULL)
                        {
                            if (nptrs > 0u)
                            {
                                memcpy(ni, ptr_iids, (size_t)nptrs * sizeof(uint32_t));
                                memcpy(no, ptr_objs, (size_t)nptrs);
                            }
                            ptr_iids = ni;
                            ptr_objs = no;
                            ptr_cap = ncap;
                        }
                        else
                        {
                            fallback = true;
                        }
                    }
                    for (uint32_t k = 0u; k < lp_cnt && !fallback; k += 1u)
                    {
                        if (obj_alive[lp_objs[k]] != 0u)
                        {
                            ptr_iids[nptrs] = lp_iids[k];
                            ptr_objs[nptrs] = lp_objs[k];
                            nptrs += 1u;
                        }
                    }
                }
            }

            if (!fallback && alive_count != 0u && nptrs > 0u)
            {
                // Sort ptr_iids/ptr_objs ascending (already nearly sorted: bb0 allocas then late_ptrs).
                for (uint32_t k = 1u; k < nptrs; k += 1u)
                {
                    if (ptr_iids[k] < ptr_iids[k - 1u])
                    {
                        const uint32_t ki = ptr_iids[k];
                        const uint8_t ko = ptr_objs[k];
                        uint32_t pos = k;
                        while (pos > 0u && ptr_iids[pos - 1u] > ki)
                        {
                            ptr_iids[pos] = ptr_iids[pos - 1u];
                            ptr_objs[pos] = ptr_objs[pos - 1u];
                            pos -= 1u;
                        }
                        ptr_iids[pos] = ki;
                        ptr_objs[pos] = ko;
                    }
                }
                const uint32_t min_p = ptr_iids[0];
                const uint32_t max_p = ptr_iids[nptrs - 1u];
                const uint32_t span_p = max_p - min_p;
                uint8_t lut_buf[256];
                uint8_t* lut = NULL;
                if (span_p < 256u)
                {
                    memset(lut_buf, 255, (size_t)span_p + 1u);
                    for (uint32_t k = 0u; k < nptrs; k += 1u)
                    {
                        lut_buf[ptr_iids[k] - min_p] = ptr_objs[k];
                    }
                    lut = lut_buf;
                }
                else if (nptrs > 4u && span_p < 65536u)
                {
                    uint8_t* const slut = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)span_p + 1u, 64u);
                    if (slut != NULL)
                    {
                        memset(slut, 255, (size_t)span_p + 1u);
                        for (uint32_t k = 0u; k < nptrs; k += 1u)
                        {
                            slut[ptr_iids[k] - min_p] = ptr_objs[k];
                        }
                        lut = slut;
                    }
                }
                WfPromoScalHit stack_hits[256];
                WfPromoScalScanCtx sc = {
                    .fn = fn,
                    .ptr_iids = ptr_iids,
                    .ptr_objs = ptr_objs,
                    .lut = lut,
                    .obj_sz = obj_sz,
                    .obj_alive = obj_alive,
                    .hits = stack_hits,
                    .scratch = scratch,
                    .nptrs = nptrs,
                    .min_p = min_p,
                    .span_p = span_p,
                    .late_id = late_id,
                    .alive_count = alive_count,
                    .hit_cnt = 0u,
                    .hit_cap = 256u,
                    .is_union = allow_union,
                    .hits_on_stack = true,
                    .fallback = false,
                };
                wf_promo_scal_scan_ptrs_avx512(&sc);
                fallback = sc.fallback;
                alive_count = sc.alive_count;

                if (!fallback && alive_count != 0u)
                {
                    const bool bb0_has_preds = fn->blocks[0].pred_count != 0u;
                    const uint32_t obj_cnt = oi;
                    uint32_t ty_mask[256];
                    uint32_t first_bb[256];
                    uint32_t def_bb[256];
                    uint32_t first_read_bb[256];
                    uint32_t last_read_bb[256];
                    uint32_t last_dom_bb[256];
                    uint8_t multi_bb[256];
                    uint8_t multi_def[256];
                    uint8_t dom_ok[256];
                    uint8_t pty[256];
                    uint32_t dom_def_bb[256];
                    uint32_t obj_home[256];
                    for (uint32_t a = 0u; a < obj_cnt; a += 1u)
                    {
                        ty_mask[a] = 0u;
                        first_bb[a] = UINT32_MAX;
                        def_bb[a] = UINT32_MAX;
                        first_read_bb[a] = UINT32_MAX;
                        last_read_bb[a] = UINT32_MAX;
                        last_dom_bb[a] = UINT32_MAX;
                        multi_bb[a] = 0u;
                        multi_def[a] = 0u;
                        dom_ok[a] = 1u;
                        dom_def_bb[a] = UINT32_MAX;
                        obj_home[a] = UINT32_MAX;
                    }
                    uint32_t stack_hit_bb[256];
                    uint32_t* hit_bb = stack_hit_bb;
                    if (sc.hit_cnt > 256u)
                    {
                        hit_bb = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)sc.hit_cnt * sizeof(uint32_t), 64u);
                    }
                    const bool try_dom = old_nb <= 128u;
                    uint32_t cur_b = 0u;
                    uint32_t store_hits = 0u;
                    for (uint32_t h = 0u; h < sc.hit_cnt; h += 1u)
                    {
                        const WfPromoScalHit sh = sc.hits[h];
                        const uint32_t a = sh.obj;
                        if (obj_alive[a] == 0u)
                        {
                            continue;
                        }
                        cur_b = wf_promo_scal_find_bb(fn->blocks, old_nb, cur_b, sh.id);
                        if (hit_bb != NULL)
                        {
                            hit_bb[h] = cur_b;
                        }
                        ty_mask[a] |= UINT32_C(1) << sh.ty;
                        if (first_bb[a] == UINT32_MAX)
                        {
                            first_bb[a] = cur_b;
                        }
                        else if (first_bb[a] != cur_b)
                        {
                            multi_bb[a] = 1u;
                        }
                        if (sh.is_store != 0u)
                        {
                            store_hits += 1u;
                            if (def_bb[a] == UINT32_MAX)
                            {
                                def_bb[a] = cur_b;
                                if (last_read_bb[a] == cur_b && (cur_b > 0u || bb0_has_preds))
                                {
                                    multi_def[a] = 1u;
                                    multi_bb[a] = 1u;
                                }
                            }
                            else if (def_bb[a] != cur_b)
                            {
                                multi_def[a] = 1u;
                            }
                        }
                        else
                        {
                            if (first_read_bb[a] == UINT32_MAX)
                            {
                                first_read_bb[a] = cur_b;
                            }
                            last_read_bb[a] = cur_b;
                            if (try_dom && multi_def[a] == 0u && dom_ok[a] != 0u && def_bb[a] != UINT32_MAX &&
                                def_bb[a] != cur_b && last_dom_bb[a] != cur_b)
                            {
                                if (def_bb[a] == 0u && !bb0_has_preds)
                                {
                                    last_dom_bb[a] = cur_b;
                                }
                                else if (wf_promo_dom_bounded(fn->blocks, fn->preds, def_bb[a], cur_b))
                                {
                                    last_dom_bb[a] = cur_b;
                                }
                                else
                                {
                                    dom_ok[a] = 0u;
                                }
                            }
                        }
                    }

                    uint32_t max_add_h = 8192u / (old_nb < 64u ? 64u : old_nb);
                    if (max_add_h < 16u)
                    {
                        max_add_h = 16u;
                    }
                    const uint32_t word_lim = old_nh == 0u ? 64u : ((old_nh + 63u) & ~63u);
                    const uint32_t word_slack = word_lim - old_nh;
                    if ((old_nh <= 64u || old_nb >= 128u) && max_add_h > word_slack)
                    {
                        max_add_h = word_slack;
                    }
                    uint32_t added_homes = 0u;
                    uint32_t dom_def_cnt = 0u;
                    bool has_standalone_alive = false;
                    for (uint32_t a = 0u; a < obj_cnt && !fallback; a += 1u)
                    {
                        if (obj_alive[a] == 0u)
                        {
                            continue;
                        }
                        if (!wf_promo_types_compat(ty_mask[a], obj_sz[a]))
                        {
                            if (sc.is_union)
                            {
                                fallback = true;
                            }
                            else
                            {
                                obj_alive[a] = 0u;
                                alive_count -= 1u;
                            }
                            continue;
                        }
                        pty[a] = wf_promo_canon_ty(ty_mask[a], obj_sz[a]);
                        if ((ty_mask[a] & ((UINT32_C(1) << WF_IR_TY_PTR) | (UINT32_C(1) << WF_IR_TY_F64))) ==
                            ((UINT32_C(1) << WF_IR_TY_PTR) | (UINT32_C(1) << WF_IR_TY_F64)))
                        {
                            if (pty[a] == WF_IR_TY_PTR || pty[a] == WF_IR_TY_F64)
                            {
                                fallback = true;
                                continue;
                            }
                        }
                        if (multi_bb[a] != 0u && def_bb[a] != UINT32_MAX)
                        {
                            const bool is_dom =
                                multi_def[a] == 0u &&
                                ((def_bb[a] == 0u && !bb0_has_preds) ||
                                 (try_dom && dom_ok[a] != 0u &&
                                  (first_read_bb[a] == UINT32_MAX || first_read_bb[a] >= def_bb[a])));
                            if (is_dom)
                            {
                                dom_def_bb[a] = def_bb[a];
                                dom_def_cnt += 1u;
                            }
                            else if (added_homes < max_add_h)
                            {
                                obj_home[a] = old_nh + added_homes;
                                added_homes += 1u;
                            }
                            else
                            {
                                obj_alive[a] = 0u;
                                alive_count -= 1u;
                                continue;
                            }
                        }
                        if (obj_iid[a] != none)
                        {
                            has_standalone_alive = true;
                        }
                    }

                    bool all_late_promoted =
                        has_late_subs && late_small_count == ssa_hint->late_sub_count && alive_count != 0u;
                    for (uint32_t lk = first_late_obj; lk < obj_cnt && all_late_promoted; lk += 1u)
                    {
                        all_late_promoted = obj_alive[lk] != 0u;
                    }
                    bool has_work = has_standalone_alive || all_late_promoted;
                    if (!has_work)
                    {
                        for (uint32_t k = 0u; k < lp_cnt && !has_work; k += 1u)
                        {
                            has_work = lp_iids[k] != late_id && obj_alive[lp_objs[k]] != 0u;
                        }
                        for (uint32_t h = 0u; h < sc.hit_cnt && !has_work; h += 1u)
                        {
                            has_work = obj_alive[sc.hits[h].obj] != 0u;
                        }
                    }

                    if (!fallback && alive_count != 0u && has_work)
                    {
                        const uint32_t total_nh = old_nh + added_homes;
                        uint8_t* new_htys = NULL;
                        WfOptHomeWrite* new_hw_arr = NULL;
                        WfPromoScalHw stack_hw[128];
                        WfPromoScalHw* pend_hw = stack_hw;
                        uint32_t pend_hw_cap = 128u;
                        bool arena_ok = true;
                        if (added_homes > 0u)
                        {
                            if (store_hits > pend_hw_cap)
                            {
                                pend_hw = (WfPromoScalHw*)wf_opt_ir_arena_alloc(
                                    scratch, (size_t)store_hits * sizeof(WfPromoScalHw), 64u);
                                pend_hw_cap = pend_hw != NULL ? store_hits : 0u;
                            }
                            new_htys = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)total_nh, 8u);
                            const uint32_t max_hw = fn->home_write_count + store_hits;
                            new_hw_arr = (WfOptHomeWrite*)wf_opt_ir_arena_alloc(
                                &mod->arena, (size_t)max_hw * sizeof(WfOptHomeWrite), 8u);
                            arena_ok = pend_hw != NULL && new_htys != NULL && new_hw_arr != NULL;
                        }
                        if (arena_ok)
                        {
                            WfOptInst* const w_insts = fn->insts;
                            WfOptInstAux* const w_aux = fn->aux;
                            const WfOptInst nop_in = { WF_IR_OP_NOP, WF_IR_TY_VOID, 0u, none, none, none };
                            const WfOptInstAux zero_ax = { 0u, 0u, 0u };
                            for (uint32_t a = 0u; a < first_late_obj; a += 1u)
                            {
                                if (obj_alive[a] != 0u)
                                {
                                    w_insts[obj_iid[a]] = nop_in;
                                    w_aux[obj_iid[a]] = zero_ax;
                                }
                            }
                            if (all_late_promoted)
                            {
                                w_insts[late_id] = nop_in;
                                w_aux[late_id] = zero_ax;
                            }
                            for (uint32_t k = 0u; k < lp_cnt; k += 1u)
                            {
                                if (lp_iids[k] != late_id && obj_alive[lp_objs[k]] != 0u)
                                {
                                    w_insts[lp_iids[k]] = nop_in;
                                    w_aux[lp_iids[k]] = zero_ax;
                                }
                            }

                            uint32_t cur_val[256];
                            uint32_t bb_gen[256];
                            uint32_t dom_def_val[256];
                            uint8_t dirty[256];
                            memset(bb_gen, 0, (size_t)obj_cnt * sizeof(uint32_t));
                            uint32_t dirty_cnt = 0u;
                            uint32_t pend_hw_cnt = 0u;
                            uint32_t rw_b = 0u;
                            bool have_rw_b = false;

                            for (uint32_t h = 0u; h < sc.hit_cnt; h += 1u)
                            {
                                const WfPromoScalHit sh = sc.hits[h];
                                const uint32_t a = sh.obj;
                                if (obj_alive[a] == 0u)
                                {
                                    continue;
                                }
                                const uint32_t nb_idx =
                                    hit_bb != NULL ? hit_bb[h] : wf_promo_scal_find_bb(fn->blocks, old_nb, rw_b, sh.id);
                                if (have_rw_b && nb_idx != rw_b)
                                {
                                    if (dom_def_cnt != 0u)
                                    {
                                        for (uint32_t x = 0u; x < obj_cnt; x += 1u)
                                        {
                                            if (dom_def_bb[x] == rw_b)
                                            {
                                                dom_def_val[x] = cur_val[x];
                                            }
                                        }
                                    }
                                    if (dirty_cnt > 0u)
                                    {
                                        for (uint32_t d = 1u; d < dirty_cnt; d += 1u)
                                        {
                                            const uint8_t key = dirty[d];
                                            uint32_t pos = d;
                                            while (pos > 0u && obj_home[dirty[pos - 1u]] > obj_home[key])
                                            {
                                                dirty[pos] = dirty[pos - 1u];
                                                pos -= 1u;
                                            }
                                            dirty[pos] = key;
                                        }
                                        for (uint32_t d = 0u; d < dirty_cnt; d += 1u)
                                        {
                                            const uint32_t da = dirty[d];
                                            pend_hw[pend_hw_cnt++] = (WfPromoScalHw){
                                                .bb = rw_b,
                                                .home = obj_home[da],
                                                .val = cur_val[da],
                                            };
                                        }
                                        dirty_cnt = 0u;
                                    }
                                }
                                rw_b = nb_idx;
                                have_rw_b = true;
                                const uint32_t cur_gen = rw_b + 1u;
                                const uint32_t id = sh.id;
                                const WfOptInst in = w_insts[id];
                                if (sh.is_store == 0u)
                                {
                                    uint32_t fv = none;
                                    if ((bb_gen[a] & UINT32_C(0x7FFFFFFF)) == cur_gen)
                                    {
                                        fv = cur_val[a];
                                    }
                                    else if (obj_home[a] != UINT32_MAX)
                                    {
                                        if (rw_b != 0u || bb0_has_preds)
                                        {
                                            fv = old_ni + obj_home[a];
                                        }
                                    }
                                    else if (dom_def_bb[a] != UINT32_MAX && rw_b > dom_def_bb[a])
                                    {
                                        fv = dom_def_val[a];
                                    }
                                    if (fv == none)
                                    {
                                        w_insts[id] = (WfOptInst){ WF_IR_OP_UNDEF, in.ty, 0u, none, none, none };
                                        w_aux[id] = zero_ax;
                                    }
                                    else if (pty[a] != in.ty)
                                    {
                                        const uint8_t cop =
                                            (pty[a] == WF_IR_TY_PTR && in.ty == WF_IR_TY_I64)
                                                ? (uint8_t)WF_IR_OP_PTRTOINT
                                            : (pty[a] == WF_IR_TY_I64 && in.ty == WF_IR_TY_PTR)
                                                ? (uint8_t)WF_IR_OP_INTTOPTR
                                                : (uint8_t)WF_IR_OP_BITCAST;
                                        w_insts[id] = (WfOptInst){ cop, in.ty, 0u, fv, none, none };
                                        w_aux[id] = zero_ax;
                                    }
                                    else if (fv < old_ni && w_insts[fv].op == WF_IR_OP_ICONST &&
                                             w_insts[fv].ty == in.ty)
                                    {
                                        w_insts[id] = w_insts[fv];
                                        w_aux[id] = w_aux[fv];
                                    }
                                    else
                                    {
                                        w_insts[id] = (WfOptInst){ WF_IR_OP_BITCAST, in.ty, 0u, fv, none, none };
                                        w_aux[id] = zero_ax;
                                        if (fv >= old_ni)
                                        {
                                            cur_val[a] = id;
                                            if (bb_gen[a] != (cur_gen | UINT32_C(0x80000000)))
                                            {
                                                bb_gen[a] = cur_gen;
                                            }
                                        }
                                    }
                                }
                                else
                                {
                                    uint32_t mv = in.op1;
                                    const uint8_t vty = sh.ty;
                                    if (vty != pty[a])
                                    {
                                        const uint8_t cop =
                                            (vty == WF_IR_TY_PTR && pty[a] == WF_IR_TY_I64)
                                                ? (uint8_t)WF_IR_OP_PTRTOINT
                                            : (vty == WF_IR_TY_I64 && pty[a] == WF_IR_TY_PTR)
                                                ? (uint8_t)WF_IR_OP_INTTOPTR
                                                : (uint8_t)WF_IR_OP_BITCAST;
                                        w_insts[id] = (WfOptInst){ cop, pty[a], 0u, mv, none, none };
                                        w_aux[id] = zero_ax;
                                        mv = id;
                                    }
                                    else if (mv >= old_ni)
                                    {
                                        w_insts[id] = (WfOptInst){ WF_IR_OP_BITCAST, pty[a], 0u, mv, none, none };
                                        w_aux[id] = zero_ax;
                                        mv = id;
                                    }
                                    else
                                    {
                                        w_insts[id] = nop_in;
                                        w_aux[id] = zero_ax;
                                    }
                                    cur_val[a] = mv;
                                    if (obj_home[a] != UINT32_MAX)
                                    {
                                        const uint32_t dgen = cur_gen | UINT32_C(0x80000000);
                                        if (bb_gen[a] != dgen)
                                        {
                                            dirty[dirty_cnt++] = (uint8_t)a;
                                            bb_gen[a] = dgen;
                                        }
                                    }
                                    else
                                    {
                                        bb_gen[a] = cur_gen;
                                    }
                                }
                            }
                            if (have_rw_b && dirty_cnt > 0u)
                            {
                                for (uint32_t d = 1u; d < dirty_cnt; d += 1u)
                                {
                                    const uint8_t key = dirty[d];
                                    uint32_t pos = d;
                                    while (pos > 0u && obj_home[dirty[pos - 1u]] > obj_home[key])
                                    {
                                        dirty[pos] = dirty[pos - 1u];
                                        pos -= 1u;
                                    }
                                    dirty[pos] = key;
                                }
                                for (uint32_t d = 0u; d < dirty_cnt; d += 1u)
                                {
                                    const uint32_t da = dirty[d];
                                    pend_hw[pend_hw_cnt++] = (WfPromoScalHw){
                                        .bb = rw_b,
                                        .home = obj_home[da],
                                        .val = cur_val[da],
                                    };
                                }
                            }
                            if (added_homes > 0u)
                            {
                                if (old_nh > 0u)
                                {
                                    memcpy(new_htys, fn->home_tys, (size_t)old_nh);
                                }
                                for (uint32_t a = 0u; a < obj_cnt; a += 1u)
                                {
                                    if (obj_alive[a] != 0u && obj_home[a] != UINT32_MAX)
                                    {
                                        new_htys[obj_home[a]] = pty[a];
                                    }
                                }
                                uint32_t hw_out = 0u;
                                uint32_t ph = 0u;
                                for (uint32_t b = 0u; b < old_nb; b += 1u)
                                {
                                    const WfOptBlock pblk = fn->blocks[b];
                                    const uint32_t boff = hw_out;
                                    if (pblk.hw_count > 0u)
                                    {
                                        memcpy(new_hw_arr + hw_out, fn->home_writes + pblk.hw_off,
                                               (size_t)pblk.hw_count * sizeof(WfOptHomeWrite));
                                        hw_out += pblk.hw_count;
                                    }
                                    while (ph < pend_hw_cnt && pend_hw[ph].bb == b)
                                    {
                                        new_hw_arr[hw_out++] = (WfOptHomeWrite){
                                            .home = pend_hw[ph].home,
                                            .val = pend_hw[ph].val,
                                        };
                                        ph += 1u;
                                    }
                                    fn->blocks[b].hw_off = boff;
                                    fn->blocks[b].hw_count = hw_out - boff;
                                }
                                fn->home_tys = new_htys;
                                fn->home_count = total_nh;
                                fn->home_writes = new_hw_arr;
                                fn->home_write_count = hw_out;
                            }
                            *out_rewrote = true;
                        }
                    }
                }
            }
            scratch->used = scratch_saved;
        }
    }
    return ok;
}

// Main unified promotion entry point (#6315, #5759).

// Main scalar and small-union promotion entry point (#5759).
// Phase 0 collects bb0 <= 16B static allocas on the stack and kills direct call_args/phi_args/home_writes
// escapes via AVX-512 with zero arena allocation.
// Returns true iff FN was rewritten (so callers invalidate draft_inst identity for inliner row tracking).
static BUSTER_WF_PROMO_SCAL_WARM bool wf_opt_promote_func(WfOptModule* mod, WfOptFunc* fn, WfOptIrArena* scratch,
                                                          const WfOptSsaBuilder* ssa_hint)
{
    bool rewrote = false;
    if (fn->block_count != 0u && fn->inst_count != 0u && fn->inst_count <= 262144u)
    {
        const WfOptInst* const insts = fn->insts;
        const WfOptInstAux* const aux = fn->aux;
        const bool allow_union =
            ssa_hint != NULL && (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_SMALL_UNION) != 0u && fn->inst_count <= 512u;
        const bool exact_scalars = ssa_hint != NULL && !allow_union;
        uint32_t late_id = BUSTER_WF_IR_VAL_NONE;
        uint32_t late_small_count = 0u;
        uint64_t lmask = ~UINT64_C(0);
        uint32_t cand_iid[64];
        uint8_t cand_sz[64];
        uint32_t cand_count = 0u;
        const WfOptBlock blk0 = fn->blocks[0];
        const uint32_t b0 = blk0.inst_off;
        const uint32_t b1 = b0 + blk0.inst_count;
        if (exact_scalars)
        {
            lmask = 0u;
            const bool late_ok =
                (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_LATE_SUB_OVERFLOW) == 0u &&
                ssa_hint->late_alloca_id < fn->inst_count &&
                insts[ssa_hint->late_alloca_id].op == WF_IR_OP_ALLOCA &&
                insts[ssa_hint->late_alloca_id].op0 == BUSTER_WF_IR_VAL_NONE;
            if (late_ok && ssa_hint->late_sub_count == 1u)
            {
                const uint32_t v0 = ssa_hint->late_sub0_vid;
                if (v0 < ssa_hint->var_count &&
                    (ssa_hint->vars[v0].read_flags & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u)
                {
                    const uint32_t sz = wf_ir_aux_lo(aux[ssa_hint->late_alloca_id].imm_u64);
                    if (wf_promo_size_ok(sz))
                    {
                        cand_iid[cand_count] = ssa_hint->late_alloca_id;
                        cand_sz[cand_count] = (uint8_t)sz;
                        cand_count += 1u;
                    }
                }
            }
            else if (late_ok && ssa_hint->late_sub_count >= 2u && ssa_hint->late_sub != NULL)
            {
                for (uint32_t sub = 0u; sub < (uint32_t)ssa_hint->late_sub_count; sub += 1u)
                {
                    const uint32_t v = ssa_hint->late_sub[128u + sub];
                    if (v < ssa_hint->var_count &&
                        (ssa_hint->vars[v].read_flags & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u &&
                        wf_promo_size_ok(ssa_hint->late_sub[64u + sub]))
                    {
                        lmask |= UINT64_C(1) << sub;
                        late_small_count += 1u;
                    }
                }
            }
            if (ssa_hint->small_scal_count != 0u)
            {
                const bool use_list = ssa_hint->small_scal_count <= 128u;
                const uint32_t nscan = use_list ? (uint32_t)ssa_hint->small_scal_count : ssa_hint->var_count;
                uint32_t rem = ssa_hint->unaddressed_small_scalars;
                for (uint32_t k = 0u; k < nscan && rem != 0u; k += 1u)
                {
                    const uint32_t v = use_list ? (uint32_t)ssa_hint->small_scal_vids[k] : k;
                    const WfOptSsaVar* const sv = &ssa_hint->vars[v];
                    if ((sv->read_flags & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u)
                    {
                        rem -= 1u;
                        const uint32_t id = sv->alloca_inst;
                        if (cand_count < 64u && id < fn->inst_count && id != ssa_hint->late_alloca_id &&
                            insts[id].op == WF_IR_OP_ALLOCA && insts[id].op0 == BUSTER_WF_IR_VAL_NONE)
                        {
                            const uint32_t sz = wf_ir_aux_lo(aux[id].imm_u64);
                            if (wf_promo_size_ok(sz))
                            {
                                cand_iid[cand_count] = id;
                                cand_sz[cand_count] = (uint8_t)sz;
                                cand_count += 1u;
                            }
                        }
                    }
                }
            }
            if (late_small_count != 0u)
            {
                late_id = ssa_hint->late_alloca_id;
            }
            for (uint32_t k = 1u; k < cand_count; k += 1u)
            {
                if (cand_iid[k] < cand_iid[k - 1u])
                {
                    const uint32_t ki = cand_iid[k];
                    const uint8_t ks = cand_sz[k];
                    uint32_t pos = k;
                    while (pos > 0u && cand_iid[pos - 1u] > ki)
                    {
                        cand_iid[pos] = cand_iid[pos - 1u];
                        cand_sz[pos] = cand_sz[pos - 1u];
                        pos -= 1u;
                    }
                    cand_iid[pos] = ki;
                    cand_sz[pos] = ks;
                }
            }
        }
        else
        {
            if (ssa_hint != NULL && (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_LATE_SUB_OVERFLOW) == 0u &&
                ssa_hint->late_sub_count >= 2u && ssa_hint->late_sub != NULL &&
                ssa_hint->late_alloca_id < fn->inst_count && insts[ssa_hint->late_alloca_id].op == WF_IR_OP_ALLOCA &&
                insts[ssa_hint->late_alloca_id].op0 == BUSTER_WF_IR_VAL_NONE)
            {
                for (uint32_t k = 0u; k < ssa_hint->late_sub_count; k += 1u)
                {
                    if (wf_promo_size_ok(ssa_hint->late_sub[64u + k]))
                    {
                        late_small_count += 1u;
                    }
                }
                if (late_small_count != 0u)
                {
                    late_id = ssa_hint->late_alloca_id;
                }
            }
            const __m512i v_alloca = _mm512_set1_epi32((int)WF_IR_OP_ALLOCA);
            const __m512i v_opmask = _mm512_set1_epi32(0xFF);
            uint32_t i = b0;
            for (; i + 4u <= b1; i += 4u)
            {
                const __m512i v = _mm512_loadu_si512((const void*)(insts + i));
                uint32_t hits = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)0x1111u,
                                                                       _mm512_and_si512(v, v_opmask), v_alloca);
                while (hits != 0u)
                {
                    const uint32_t lane = (uint32_t)_tzcnt_u32(hits) >> 2;
                    const uint32_t id = i + lane;
                    const uint32_t sz = wf_ir_aux_lo(aux[id].imm_u64);
                    if (id != late_id && insts[id].op0 == BUSTER_WF_IR_VAL_NONE && wf_promo_size_ok(sz))
                    {
                        if (cand_count < 64u)
                        {
                            cand_iid[cand_count] = id;
                            cand_sz[cand_count] = (uint8_t)sz;
                        }
                        cand_count += 1u;
                    }
                    hits = _blsr_u32(hits);
                }
            }
            for (; i < b1; i += 1u)
            {
                if (i != late_id && insts[i].op == WF_IR_OP_ALLOCA && insts[i].op0 == BUSTER_WF_IR_VAL_NONE)
                {
                    const uint32_t sz = wf_ir_aux_lo(aux[i].imm_u64);
                    if (wf_promo_size_ok(sz))
                    {
                        if (cand_count < 64u)
                        {
                            cand_iid[cand_count] = i;
                            cand_sz[cand_count] = (uint8_t)sz;
                        }
                        cand_count += 1u;
                    }
                }
            }
        }

        const uint32_t total_cands = cand_count + late_small_count;
        if (total_cands != 0u && total_cands <= 254u)
        {
            uint64_t alive_mask = 0u;
            const uint32_t* stack_ptr = NULL;
            const uint8_t* sz_ptr = NULL;
            bool proceed = true;
            if (cand_count > 0u && cand_count <= 64u)
            {
                stack_ptr = cand_iid;
                sz_ptr = cand_sz;
                alive_mask = cand_count == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << cand_count) - UINT64_C(1));
                const uint32_t min_a = cand_iid[0];
                const uint32_t max_a = cand_iid[cand_count - 1u];
                const uint32_t span = max_a - min_a;
                int8_t lut_buf[256];
                int8_t* lut = NULL;
                if (span < 256u)
                {
                    memset(lut_buf, -1, (size_t)span + 1u);
                    for (uint32_t k = 0u; k < cand_count; k += 1u)
                    {
                        lut_buf[cand_iid[k] - min_a] = (int8_t)k;
                    }
                    lut = lut_buf;
                }
                if (fn->call_arg_count != 0u)
                {
                    alive_mask = wf_promo_prefilter_kill_u32(fn->call_args, fn->call_arg_count, cand_iid, cand_count,
                                                             lut, min_a, span, alive_mask);
                }
                if (alive_mask != 0u && fn->phi_arg_count != 0u)
                {
                    alive_mask = wf_promo_prefilter_kill_u32(fn->phi_args, fn->phi_arg_count, cand_iid, cand_count, lut,
                                                             min_a, span, alive_mask);
                }
                if (alive_mask != 0u && fn->home_write_count != 0u)
                {
                    alive_mask = wf_promo_prefilter_kill_hw(fn->home_writes, fn->home_write_count, cand_iid, cand_count,
                                                            lut, min_a, span, alive_mask);
                }
                proceed = alive_mask != 0u || late_small_count != 0u;
            }
            if (proceed)
            {
                (void)wf_opt_promote_scalars_fast(mod, fn, scratch, ssa_hint, late_id, late_small_count, lmask,
                                                  cand_count, stack_ptr, sz_ptr, alive_mask, allow_union, &rewrote);
            }
        }
    }
    return rewrote;
}
