// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unified non-escaping aggregate & scalar promotion pass (#6315, #5759).
// Promotes static <= 64-byte bb0 allocas whose addresses never escape into SSA values (zero homes for
// single-block and bb0-only-written pieces; Homes-IR homes for cross-block mutable pieces), and lowers
// register-ABI aggregate parameters, call results, call arguments and returns directly via agg.get /
// agg.make / agg.make2 without frame copies.
#pragma once

#define BUSTER_WF_PROMO_MAX_OBJ_BYTES 64u
#define BUSTER_WF_PROMO_MAX_PIECES 8u
#define BUSTER_WF_PROMO_HOME_TAG UINT32_C(0x80000000)
#define BUSTER_WF_PROMO_FWD_TAG UINT32_C(0x40000000)
#define BUSTER_WF_PROMO_TAG_MASK UINT32_C(0xC0000000)

#if defined(__clang__) && defined(__x86_64__) && defined(__ELF__)
#define BUSTER_WF_PROMO_COLD __attribute__((cold, section(".wf_opt_promo")))
#define BUSTER_WF_PROMO_WARM __attribute__((noinline, cold, minsize, section(".wf_opt_promo")))
#define BUSTER_WF_PROMO_OZ __attribute__((noinline, cold, minsize, section(".wf_opt_promo")))
#define BUSTER_WF_PROMO_SCAL_COLD __attribute__((noinline, cold, minsize, aligned(16), section(".wf_opt_promo_s")))
#define BUSTER_WF_PROMO_SCAL_WARM __attribute__((noinline, cold, minsize, section(".wf_opt_promo_s")))
#define BUSTER_WF_PROMO_SCAL_OZ __attribute__((noinline, cold, minsize, section(".wf_opt_promo_s")))
#elif defined(__GNUC__) && defined(__x86_64__) && defined(__ELF__)
#define BUSTER_WF_PROMO_COLD __attribute__((cold, section(".wf_opt_promo")))
#define BUSTER_WF_PROMO_WARM __attribute__((noinline, section(".wf_opt_promo")))
#define BUSTER_WF_PROMO_OZ __attribute__((noinline, section(".wf_opt_promo")))
#define BUSTER_WF_PROMO_SCAL_COLD __attribute__((noinline, cold, aligned(16), section(".wf_opt_promo_s")))
#define BUSTER_WF_PROMO_SCAL_WARM __attribute__((noinline, section(".wf_opt_promo_s")))
#define BUSTER_WF_PROMO_SCAL_OZ __attribute__((noinline, section(".wf_opt_promo_s")))
#else
#define BUSTER_WF_PROMO_COLD
#define BUSTER_WF_PROMO_WARM __attribute__((noinline))
#define BUSTER_WF_PROMO_OZ __attribute__((noinline))
#define BUSTER_WF_PROMO_SCAL_COLD __attribute__((noinline))
#define BUSTER_WF_PROMO_SCAL_WARM __attribute__((noinline))
#define BUSTER_WF_PROMO_SCAL_OZ __attribute__((noinline))
#endif

_Static_assert(WF_IR_TY_COUNT <= 32u, "compact uint32_t ty_masks assumes <= 32 IR types");

typedef struct WfPromoPiece WfPromoPiece;
struct WfPromoPiece
{
    uint8_t off;
    uint8_t size;
    uint8_t ty;
    uint8_t pad;
    uint32_t home;   // UINT32_MAX when 0-home (single-block, never-written, or single-def-block dominating)
    uint32_t def_bb; // defining block when single-def-block dominating 0-home, else UINT32_MAX
    uint32_t def_val;
};

typedef struct WfPromoObj WfPromoObj;
struct WfPromoObj
{
    uint32_t alloca_iid;
    uint8_t size;
    uint8_t alive;
    uint8_t piece_count;
    uint8_t abi_hints; // bit 0: eb0 SSE, bit 1: eb1 SSE, bit 2: vec16, bit 3: vec32, bit 4: vec64
    uint32_t piece_first;
    uint32_t ty_off;
    uint64_t split_pts;
    uint64_t scalar_bytes;
};

typedef struct WfPromoCopyEdge WfPromoCopyEdge;
struct WfPromoCopyEdge
{
    uint16_t src_obj;
    uint16_t dst_obj;
    uint8_t src_off;
    uint8_t dst_off;
    uint8_t len;
    uint8_t pad;
};

typedef struct WfPromoAggSlot WfPromoAggSlot;
struct WfPromoAggSlot
{
    uint16_t obj;
    uint8_t off;
    uint8_t sz;
    uint32_t snap_off;
};

typedef struct WfPromoUnpackSlot WfPromoUnpackSlot;
struct WfPromoUnpackSlot
{
    uint32_t v0;
    uint32_t v1;
    uint8_t t0;
    uint8_t t1;
    uint16_t pad;
};

typedef struct WfPromoCallPatch WfPromoCallPatch;
struct WfPromoCallPatch
{
    uint32_t slot;
    uint32_t val;
};

typedef struct WfPromoOut WfPromoOut;
struct WfPromoOut
{
    WfOptInst* insts;
    WfOptInstAux* aux;
    uint32_t inst_count;
    uint32_t inst_cap;

    uint64_t* synth_bits;
    uint32_t* synth_fixup;
    uint32_t synth_fix_cnt;
    uint32_t synth_fix_cap;

    WfOptHomeWrite* home_writes;
    uint32_t hw_count;
    uint32_t hw_cap;

    WfOptConst128* const_pool;
    uint32_t cp_count;
    uint32_t cp_cap;

    bool oom;
};

_Static_assert(WF_IR_OP_COUNT <= 128u, "wf_promo_op_rm_nibble AVX-512 vpermi2b LUT assumes <= 128 opcodes");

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

static const uint16_t wf_promo_4bit_to_nibble[16] = {
    0x0000u, 0x000Fu, 0x00F0u, 0x00FFu, 0x0F00u, 0x0F0Fu, 0x0FF0u, 0x0FFFu,
    0xF000u, 0xF00Fu, 0xF0F0u, 0xF0FFu, 0xFF00u, 0xFF0Fu, 0xFFF0u, 0xFFFFu,
};

static inline BUSTER_WF_PROMO_COLD uint64_t wf_promo_interior_mask(uint32_t off, uint32_t size)
{
    return size <= 1u ? UINT64_C(0) : (((UINT64_C(1) << (size - 1u)) - UINT64_C(1)) << (off + 1u));
}

static inline BUSTER_WF_PROMO_COLD uint64_t wf_promo_range_mask(uint32_t off, uint32_t size)
{
    return size == 0u    ? UINT64_C(0)
           : size >= 64u ? ~UINT64_C(0)
                         : (((UINT64_C(1) << size) - UINT64_C(1)) << off);
}

// Whether a non-volatile agg.store of SZ bytes from an unpacked register-ABI PARAM/CALL of class CLS and size SRC_SZ
// can be emitted directly as 1-2 exact-width scalar/vector stores covering [0, SZ) with zero over-write past SZ.
static inline BUSTER_WF_PROMO_COLD bool wf_promo_ext_store_exact(uint8_t cls, uint32_t src_sz, uint32_t sz)
{
    const uint8_t p0 = wf_ir_abi_part(cls, 0u);
    const uint8_t p1 = wf_ir_abi_part(cls, 1u);
    bool ok = false;
    if (sz != 0u && src_sz == sz)
    {
        if (p0 == 3u)
        {
            ok = sz == wf_ir_abi_part_bytes(cls);
        }
        else if (p0 != 0u && p1 == 0u)
        {
            ok = p0 == 1u ? (sz == 1u || sz == 2u || sz == 4u || sz == 8u) : (sz == 4u || sz == 8u);
        }
        else if (p0 != 0u && p1 != 0u && sz > 8u && sz <= 16u)
        {
            const uint32_t rem = sz - 8u;
            ok = p1 == 1u ? (rem == 1u || rem == 2u || rem == 4u || rem == 8u) : (rem == 4u || rem == 8u);
        }
    }
    return ok;
}

// ABI class and byte size of a PARAM or CALL/CALL_IND aggregate value V.
static inline BUSTER_WF_PROMO_COLD bool wf_promo_ext_agg_store_ok(const WfOptFunc* fn, uint32_t store_i, uint32_t src_v, uint32_t sz)
{
    bool ok = false;
    if ((fn->insts[store_i].flags & BUSTER_WF_IR_F_VOLATILE) == 0u && src_v < fn->inst_count)
    {
        const WfOptInst sin = fn->insts[src_v];
        uint8_t cls = WF_IR_ABI_NONE;
        uint32_t src_sz = 0u;
        if (sin.op == WF_IR_OP_PARAM)
        {
            cls = (uint8_t)(fn->aux[src_v].meta >> BUSTER_WF_IR_ABI_SHIFT);
            src_sz = wf_ir_aux_hi(fn->aux[src_v].imm_u64);
        }
        else if (sin.op == WF_IR_OP_CALL || sin.op == WF_IR_OP_CALL_IND)
        {
            const uint32_t at = fn->aux[src_v].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
            if (at != 0u && at - 1u < fn->const_pool_count)
            {
                cls = (uint8_t)fn->const_pool[at - 1u].hi;
                src_sz = (uint32_t)fn->const_pool[at - 1u].lo;
            }
        }
        ok = wf_promo_ext_store_exact(cls, src_sz, sz);
    }
    return ok;
}

static inline BUSTER_WF_PROMO_COLD uint8_t wf_promo_val_ty(const WfOptFunc* fn, uint32_t v)
{
    return v < fn->inst_count                  ? fn->insts[v].ty
           : v < fn->inst_count + fn->home_count ? fn->home_tys[v - fn->inst_count]
                                                 : (uint8_t)WF_IR_TY_VOID;
}

static BUSTER_WF_PROMO_WARM uint32_t wf_promo_emit(WfPromoOut* out, uint8_t op, uint8_t ty, uint16_t flags, uint32_t op0, uint32_t op1,
                              uint32_t op2, uint64_t imm_u64, uint32_t alias_id, uint32_t meta)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (!out->oom && out->inst_count < out->inst_cap)
    {
        id = out->inst_count;
        out->insts[id] = (WfOptInst){
            .op = op,
            .ty = ty,
            .flags = flags,
            .op0 = op0,
            .op1 = op1,
            .op2 = op2,
        };
        out->aux[id] = (WfOptInstAux){
            .imm_u64 = imm_u64,
            .alias_id = alias_id,
            .meta = meta,
        };
        out->synth_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
        const uint8_t nib = wf_promo_op_rm_nibble[op < WF_IR_OP_COUNT ? op : 0u];
        if (((nib & 0x2u) != 0u && op0 != BUSTER_WF_IR_VAL_NONE && (op0 & BUSTER_WF_PROMO_TAG_MASK) != 0u) ||
            ((nib & 0x4u) != 0u && op1 != BUSTER_WF_IR_VAL_NONE && (op1 & BUSTER_WF_PROMO_TAG_MASK) != 0u) ||
            ((nib & 0x8u) != 0u && op2 != BUSTER_WF_IR_VAL_NONE && (op2 & BUSTER_WF_PROMO_TAG_MASK) != 0u))
        {
            if (out->synth_fix_cnt < out->synth_fix_cap)
            {
                out->synth_fixup[out->synth_fix_cnt++] = id;
            }
            else
            {
                out->oom = true;
            }
        }
        out->inst_count = id + 1u;
    }
    else
    {
        out->oom = true;
    }
    return id;
}

static inline BUSTER_WF_PROMO_COLD uint32_t wf_promo_next_set_bit(const uint64_t* bits, uint32_t pos, uint32_t limit)
{
    uint32_t found = limit;
    if (pos < limit)
    {
        uint32_t w = pos >> 6;
        const uint32_t last_w = (limit - 1u) >> 6;
        uint64_t word = bits[w] & (~UINT64_C(0) << (pos & 63u));
        while (word == 0u && w < last_w)
        {
            w += 1u;
            word = bits[w];
        }
        if (word != 0u)
        {
            const uint32_t bit = (w << 6) + (uint32_t)_tzcnt_u64(word);
            if (bit < limit)
            {
                found = bit;
            }
        }
    }
    return found;
}

static inline BUSTER_WF_PROMO_COLD void wf_promo_copy_and_ramp(WfOptInst* dst_i, const WfOptInst* src_i, WfOptInstAux* dst_a,
                                          const WfOptInstAux* src_a, uint32_t* val_map_dst, uint32_t dst_base,
                                          uint32_t cnt)
{
    wf_opt_ssa_copy16_inline(dst_i, src_i, cnt);
    wf_opt_ssa_copy16_inline(dst_a, src_a, cnt);
    const __m512i v_ramp = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const __m512i v_step = _mm512_set1_epi32(16);
    __m512i v_cur = _mm512_add_epi32(_mm512_set1_epi32((int)dst_base), v_ramp);
    uint32_t k = 0u;
    for (; k + 16u <= cnt; k += 16u)
    {
        _mm512_storeu_si512((void*)(val_map_dst + k), v_cur);
        v_cur = _mm512_add_epi32(v_cur, v_step);
    }
    if (k < cnt)
    {
        const __mmask16 km = (__mmask16)((1u << (cnt - k)) - 1u);
        _mm512_mask_storeu_epi32((void*)(val_map_dst + k), km, v_cur);
    }
}

// Load an exact 1024-bit bitset window when (max_id - (min_id & ~63)) < 1024, else OR-fold into a 1024-bit
// in-register bloom filter (id & 1023). Callers allocate >= bit_words + 16 zeroed words so 16-word reads are safe.
static BUSTER_WF_PROMO_WARM bool wf_promo_load_vec1024(const uint64_t* bits, uint32_t min_id, uint32_t max_id,
                                                       uint64_t* opt_bloom, __m512i* out_base, __m512i* out_lo,
                                                       __m512i* out_hi)
{
    const uint32_t base = min_id & ~63u;
    const bool exact = (max_id - base) < 1024u;
    if (exact)
    {
        const uint8_t* const pb = (const uint8_t*)(bits + (base >> 6));
        *out_base = _mm512_set1_epi32((int)base);
        *out_lo = _mm512_loadu_si512((const void*)pb);
        *out_hi = _mm512_loadu_si512((const void*)(pb + 64u));
    }
    else
    {
        __m512i lo = _mm512_setzero_si512();
        __m512i hi = _mm512_setzero_si512();
        const uint32_t w0 = (min_id >> 6) & ~15u;
        const uint32_t w1 = (max_id >> 6) + 1u;
        for (uint32_t w = w0; w < w1; w += 16u)
        {
            lo = _mm512_or_si512(lo, _mm512_loadu_si512((const void*)(bits + w)));
            hi = _mm512_or_si512(hi, _mm512_loadu_si512((const void*)(bits + w + 8u)));
        }
        if (opt_bloom != NULL)
        {
            _mm512_storeu_si512((void*)opt_bloom, lo);
            _mm512_storeu_si512((void*)(opt_bloom + 8u), hi);
        }
        *out_base = _mm512_setzero_si512();
        *out_lo = lo;
        *out_hi = hi;
    }
    return exact;
}

static BUSTER_WF_PROMO_WARM void wf_promo_remap_insts_avx512(WfOptInst* insts, uint32_t new_ni,
                                                             const uint64_t* synth_bits, const uint32_t* id_map,
                                                             uint32_t first_changed, uint32_t sentinel)
{
    if (first_changed < sentinel)
    {
        const uint32_t span = sentinel - first_changed;
        const __m512i v_first = _mm512_set1_epi32((int)first_changed);
        const __m512i v_span = _mm512_set1_epi32((int)span);
        const __m512i v_rm_lo = _mm512_load_si512((const void*)wf_promo_op_rm_nibble);
        const __m512i v_rm_hi = _mm512_load_si512((const void*)(wf_promo_op_rm_nibble + 64u));
        const __m512i v_op_shuf = _mm512_broadcast_i32x4(
            _mm_setr_epi32((int)0x80808080u, (int)0x80808000u, (int)0x80808000u, (int)0x80808000u));
        const __m512i v_lane_bit = _mm512_broadcast_i32x4(_mm_setr_epi32(0, 2, 4, 8));
        uint32_t i = 0u;
        for (; i + 4u <= new_ni; i += 4u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(insts + i));
            const __mmask16 in_range =
                _mm512_mask_cmplt_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v, v_first), v_span);
            if (in_range != 0u)
            {
                const uint32_t sb = (uint32_t)(synth_bits[i >> 6] >> (i & 63u)) & 0xFu;
                const __mmask16 cand_m = (__mmask16)((uint32_t)in_range & ~(uint32_t)wf_promo_4bit_to_nibble[sb]);
                const __m512i v_ops = _mm512_shuffle_epi8(v, v_op_shuf);
                const __m512i v_nib = _mm512_permutex2var_epi8(v_rm_lo, v_ops, v_rm_hi);
                const __mmask16 in_m = _mm512_mask_test_epi32_mask(cand_m, v_nib, v_lane_bit);
                if (in_m != 0u)
                {
                    const __m512i out = _mm512_mask_i32gather_epi32(v, in_m, v, (const void*)id_map, 4);
                    _mm512_mask_storeu_epi32((void*)(insts + i), in_m, out);
                }
            }
        }
        for (; i < new_ni; i += 1u)
        {
            if ((synth_bits[i >> 6] & (UINT64_C(1) << (i & 63u))) == 0u)
            {
                WfOptInst* const in = &insts[i];
                const uint8_t nib = wf_promo_op_rm_nibble[in->op];
                if ((nib & 0x2u) != 0u && in->op0 >= first_changed && in->op0 < sentinel)
                {
                    in->op0 = id_map[in->op0];
                }
                if ((nib & 0x4u) != 0u && in->op1 >= first_changed && in->op1 < sentinel)
                {
                    in->op1 = id_map[in->op1];
                }
                if ((nib & 0x8u) != 0u && in->op2 >= first_changed && in->op2 < sentinel)
                {
                    in->op2 = id_map[in->op2];
                }
            }
        }
    }
}

static BUSTER_WF_PROMO_WARM void wf_promo_remap_u32_avx512(uint32_t* arr, uint32_t n, const uint32_t* id_map,
                                                           uint32_t first_changed, uint32_t sentinel)
{
    if (first_changed < sentinel)
    {
        const uint32_t span = sentinel - first_changed;
        const __m512i v_first = _mm512_set1_epi32((int)first_changed);
        const __m512i v_span = _mm512_set1_epi32((int)span);
        uint32_t i = 0u;
        for (; i + 16u <= n; i += 16u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(arr + i));
            const __mmask16 in_m = _mm512_cmplt_epu32_mask(_mm512_sub_epi32(v, v_first), v_span);
            if (in_m != 0u)
            {
                const __m512i out = _mm512_mask_i32gather_epi32(v, in_m, v, (const void*)id_map, 4);
                _mm512_mask_storeu_epi32((void*)(arr + i), in_m, out);
            }
        }
        if (i < n)
        {
            const __mmask16 valid_m = (__mmask16)((1u << (n - i)) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(arr + i));
            const __mmask16 in_m = _mm512_mask_cmplt_epu32_mask(valid_m, _mm512_sub_epi32(v, v_first), v_span);
            if (in_m != 0u)
            {
                const __m512i out = _mm512_mask_i32gather_epi32(v, in_m, v, (const void*)id_map, 4);
                _mm512_mask_storeu_epi32((void*)(arr + i), in_m, out);
            }
        }
    }
}

static BUSTER_WF_PROMO_WARM void wf_promo_remap_hw_avx512(WfOptHomeWrite* hw, uint32_t n, const uint32_t* id_map,
                                                          uint32_t first_changed, uint32_t sentinel)
{
    if (first_changed < sentinel)
    {
        const uint32_t span = sentinel - first_changed;
        const __m512i v_first = _mm512_set1_epi32((int)first_changed);
        const __m512i v_span = _mm512_set1_epi32((int)span);
        uint32_t i = 0u;
        for (; i + 8u <= n; i += 8u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(hw + i));
            const __mmask16 in_m =
                _mm512_mask_cmplt_epu32_mask((__mmask16)0xAAAAu, _mm512_sub_epi32(v, v_first), v_span);
            if (in_m != 0u)
            {
                const __m512i out = _mm512_mask_i32gather_epi32(v, in_m, v, (const void*)id_map, 4);
                _mm512_mask_storeu_epi32((void*)(hw + i), in_m, out);
            }
        }
        for (; i < n; i += 1u)
        {
            if (hw[i].val >= first_changed && hw[i].val < sentinel)
            {
                hw[i].val = id_map[hw[i].val];
            }
        }
    }
}

// Sparse in-place AVX-512 remap: 2-ZMM exact vpermi2b window when span < 1024, else 1024-bit vpermi2b bloom + gather.
static BUSTER_WF_PROMO_WARM void wf_promo_remap_insts_sparse_avx512(WfOptInst* insts, uint32_t ni,
                                                                    const uint64_t* synth_bits,
                                                                    const uint64_t* redir_bits, const uint32_t* val_map,
                                                                    uint32_t min_r, uint32_t max_r)
{
    const uint32_t span = max_r - min_r;
    const __m512i v_min = _mm512_set1_epi32((int)min_r);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    const __m512i v_rm_lo = _mm512_load_si512((const void*)wf_promo_op_rm_nibble);
    const __m512i v_rm_hi = _mm512_load_si512((const void*)(wf_promo_op_rm_nibble + 64u));
    const __m512i v_op_shuf = _mm512_broadcast_i32x4(
        _mm_setr_epi32((int)0x80808080u, (int)0x80808000u, (int)0x80808000u, (int)0x80808000u));
    const __m512i v_lane_bit = _mm512_broadcast_i32x4(_mm_setr_epi32(0, 2, 4, 8));
    const __m512i v_one = _mm512_set1_epi32(1);
    const __m512i v_7 = _mm512_set1_epi32(7);
    __m512i v_rbase = _mm512_setzero_si512();
    __m512i v_rb_lo = _mm512_setzero_si512();
    __m512i v_rb_hi = _mm512_setzero_si512();
    const bool exact = wf_promo_load_vec1024(redir_bits, min_r, max_r, NULL, &v_rbase, &v_rb_lo, &v_rb_hi);
    uint32_t i = 0u;
    if (exact)
    {
        for (; i + 4u <= ni; i += 4u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(insts + i));
            const __mmask16 in_range =
                _mm512_mask_cmple_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v, v_min), v_span);
            const uint32_t sb = synth_bits != NULL ? ((uint32_t)(synth_bits[i >> 6] >> (i & 63u)) & 0xFu) : 0u;
            const __mmask16 cand_m = (__mmask16)((uint32_t)in_range & ~(uint32_t)wf_promo_4bit_to_nibble[sb]);
            const __m512i v_ops = _mm512_shuffle_epi8(v, v_op_shuf);
            const __m512i v_nib = _mm512_permutex2var_epi8(v_rm_lo, v_ops, v_rm_hi);
            const __mmask16 op_m = _mm512_mask_test_epi32_mask(cand_m, v_nib, v_lane_bit);
            const __m512i rel = _mm512_sub_epi32(v, v_rbase);
            const __m512i bytes = _mm512_permutex2var_epi8(v_rb_lo, _mm512_srli_epi32(rel, 3), v_rb_hi);
            const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
            const __mmask16 hit_m = _mm512_mask_test_epi32_mask(op_m, bytes, bmsk);
            if (BUSTER_UNLIKELY(hit_m != 0u))
            {
                const __m512i out = _mm512_mask_i32gather_epi32(v, hit_m, v, (const void*)val_map, 4);
                _mm512_mask_storeu_epi32((void*)(insts + i), hit_m, out);
            }
        }
    }
    else
    {
        const __m512i v_31 = _mm512_set1_epi32(31);
        const __m512i v_zero = _mm512_setzero_si512();
        for (; i + 4u <= ni; i += 4u)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(insts + i));
            const __mmask16 in_range =
                _mm512_mask_cmple_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v, v_min), v_span);
            const uint32_t sb = synth_bits != NULL ? ((uint32_t)(synth_bits[i >> 6] >> (i & 63u)) & 0xFu) : 0u;
            const __mmask16 cand_m = (__mmask16)((uint32_t)in_range & ~(uint32_t)wf_promo_4bit_to_nibble[sb]);
            const __m512i v_ops = _mm512_shuffle_epi8(v, v_op_shuf);
            const __m512i v_nib = _mm512_permutex2var_epi8(v_rm_lo, v_ops, v_rm_hi);
            const __mmask16 op_m = _mm512_mask_test_epi32_mask(cand_m, v_nib, v_lane_bit);
            const __m512i bytes = _mm512_permutex2var_epi8(v_rb_lo, _mm512_srli_epi32(v, 3), v_rb_hi);
            const __m512i bbmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(v, v_7));
            const __mmask16 bloom_m = _mm512_mask_test_epi32_mask(op_m, bytes, bbmsk);
            if (BUSTER_UNLIKELY(bloom_m != 0u))
            {
                const __m512i widx = _mm512_srli_epi32(v, 5);
                const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(v, v_31));
                const __m512i w = _mm512_mask_i32gather_epi32(v_zero, bloom_m, widx, (const void*)redir_bits, 4);
                const __mmask16 hit_m = _mm512_mask_test_epi32_mask(bloom_m, w, bmsk);
                if (hit_m != 0u)
                {
                    const __m512i out = _mm512_mask_i32gather_epi32(v, hit_m, v, (const void*)val_map, 4);
                    _mm512_mask_storeu_epi32((void*)(insts + i), hit_m, out);
                }
            }
        }
    }
    for (; i < ni; i += 1u)
    {
        if (synth_bits == NULL || (synth_bits[i >> 6] & (UINT64_C(1) << (i & 63u))) == 0u)
        {
            WfOptInst* const in = &insts[i];
            const uint8_t nib = wf_promo_op_rm_nibble[in->op];
            if ((nib & 0x2u) != 0u && (uint32_t)(in->op0 - min_r) <= span &&
                (redir_bits[in->op0 >> 6] & (UINT64_C(1) << (in->op0 & 63u))) != 0u)
            {
                in->op0 = val_map[in->op0];
            }
            if ((nib & 0x4u) != 0u && (uint32_t)(in->op1 - min_r) <= span &&
                (redir_bits[in->op1 >> 6] & (UINT64_C(1) << (in->op1 & 63u))) != 0u)
            {
                in->op1 = val_map[in->op1];
            }
            if ((nib & 0x8u) != 0u && (uint32_t)(in->op2 - min_r) <= span &&
                (redir_bits[in->op2 >> 6] & (UINT64_C(1) << (in->op2 & 63u))) != 0u)
            {
                in->op2 = val_map[in->op2];
            }
        }
    }
}

static BUSTER_WF_PROMO_WARM void wf_promo_remap_u32_sparse_avx512(uint32_t* arr, uint32_t n, const uint64_t* redir_bits,
                                                                  const uint32_t* val_map, uint32_t min_r,
                                                                  uint32_t max_r)
{
    const uint32_t span = max_r - min_r;
    const __m512i v_min = _mm512_set1_epi32((int)min_r);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    const __m512i v_one = _mm512_set1_epi32(1);
    const __m512i v_7 = _mm512_set1_epi32(7);
    const __m512i v_31 = _mm512_set1_epi32(31);
    const __m512i v_zero = _mm512_setzero_si512();
    __m512i v_rbase = v_zero;
    __m512i v_rb_lo = v_zero;
    __m512i v_rb_hi = v_zero;
    const bool exact = wf_promo_load_vec1024(redir_bits, min_r, max_r, NULL, &v_rbase, &v_rb_lo, &v_rb_hi);
    uint32_t i = 0u;
    for (; i + 16u <= n; i += 16u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(arr + i));
        const __mmask16 in_m = _mm512_mask_cmple_epu32_mask((__mmask16)0xFFFFu, _mm512_sub_epi32(v, v_min), v_span);
        const __m512i rel = _mm512_sub_epi32(v, v_rbase);
        const __m512i bytes = _mm512_permutex2var_epi8(v_rb_lo, _mm512_srli_epi32(rel, 3), v_rb_hi);
        const __m512i bbmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
        __mmask16 hit_m = _mm512_mask_test_epi32_mask(in_m, bytes, bbmsk);
        if (BUSTER_UNLIKELY(hit_m != 0u))
        {
            if (!exact)
            {
                const __m512i widx = _mm512_srli_epi32(v, 5);
                const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(v, v_31));
                const __m512i w = _mm512_mask_i32gather_epi32(v_zero, hit_m, widx, (const void*)redir_bits, 4);
                hit_m = _mm512_mask_test_epi32_mask(hit_m, w, bmsk);
            }
            if (hit_m != 0u)
            {
                const __m512i out = _mm512_mask_i32gather_epi32(v, hit_m, v, (const void*)val_map, 4);
                _mm512_mask_storeu_epi32((void*)(arr + i), hit_m, out);
            }
        }
    }
    for (; i < n; i += 1u)
    {
        const uint32_t val = arr[i];
        if ((uint32_t)(val - min_r) <= span && (redir_bits[val >> 6] & (UINT64_C(1) << (val & 63u))) != 0u)
        {
            arr[i] = val_map[val];
        }
    }
}

static BUSTER_WF_PROMO_WARM void wf_promo_remap_hw_sparse_avx512(WfOptHomeWrite* hw, uint32_t n,
                                                                 const uint64_t* redir_bits, const uint32_t* val_map,
                                                                 uint32_t min_r, uint32_t max_r)
{
    const uint32_t span = max_r - min_r;
    const __m512i v_min = _mm512_set1_epi32((int)min_r);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    const __m512i v_one = _mm512_set1_epi32(1);
    const __m512i v_7 = _mm512_set1_epi32(7);
    const __m512i v_31 = _mm512_set1_epi32(31);
    const __m512i v_zero = _mm512_setzero_si512();
    __m512i v_rbase = v_zero;
    __m512i v_rb_lo = v_zero;
    __m512i v_rb_hi = v_zero;
    const bool exact = wf_promo_load_vec1024(redir_bits, min_r, max_r, NULL, &v_rbase, &v_rb_lo, &v_rb_hi);
    uint32_t i = 0u;
    for (; i + 8u <= n; i += 8u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(hw + i));
        const __mmask16 in_m = _mm512_mask_cmple_epu32_mask((__mmask16)0xAAAAu, _mm512_sub_epi32(v, v_min), v_span);
        const __m512i rel = _mm512_sub_epi32(v, v_rbase);
        const __m512i bytes = _mm512_permutex2var_epi8(v_rb_lo, _mm512_srli_epi32(rel, 3), v_rb_hi);
        const __m512i bbmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
        __mmask16 hit_m = _mm512_mask_test_epi32_mask(in_m, bytes, bbmsk);
        if (BUSTER_UNLIKELY(hit_m != 0u))
        {
            if (!exact)
            {
                const __m512i widx = _mm512_srli_epi32(v, 5);
                const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(v, v_31));
                const __m512i w = _mm512_mask_i32gather_epi32(v_zero, hit_m, widx, (const void*)redir_bits, 4);
                hit_m = _mm512_mask_test_epi32_mask(hit_m, w, bmsk);
            }
            if (hit_m != 0u)
            {
                const __m512i out = _mm512_mask_i32gather_epi32(v, hit_m, v, (const void*)val_map, 4);
                _mm512_mask_storeu_epi32((void*)(hw + i), hit_m, out);
            }
        }
    }
    for (; i < n; i += 1u)
    {
        const uint32_t val = hw[i].val;
        if ((uint32_t)(val - min_r) <= span && (redir_bits[val >> 6] & (UINT64_C(1) << (val & 63u))) != 0u)
        {
            hw[i].val = val_map[val];
        }
    }
}

static inline BUSTER_WF_PROMO_COLD int32_t wf_promo_bsearch_late_sub(const uint32_t* offs, uint32_t n, uint64_t off64)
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

static BUSTER_WF_PROMO_WARM uint32_t wf_promo_emit_undef(WfPromoOut* out, uint8_t ty)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    return wf_promo_emit(out, WF_IR_OP_UNDEF, ty, 0u, none, none, none, 0u, 0u, 0u);
}

static BUSTER_WF_PROMO_WARM uint32_t wf_promo_emit_iconst(WfPromoOut* out, uint8_t ty, uint64_t val)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    return wf_promo_emit(out, WF_IR_OP_ICONST, ty, 0u, none, none, none, val, 0u, 0u);
}

static BUSTER_WF_PROMO_WARM uint32_t wf_promo_emit_ptr_off(WfPromoOut* out, uint32_t base_ptr, uint32_t off)
{
    uint32_t res = base_ptr;
    if (off != 0u)
    {
        const uint32_t none = BUSTER_WF_IR_VAL_NONE;
        const uint32_t c = wf_promo_emit_iconst(out, WF_IR_TY_I64, (uint64_t)off);
        res = wf_promo_emit(out, WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, base_ptr, c, none, 0u, 0u, 0u);
    }
    return res;
}

// Same-width conversion between compatible scalar types (i64<->ptr<->f64, i32<->f32).
static BUSTER_WF_PROMO_WARM uint32_t wf_promo_cast(WfPromoOut* out, uint32_t val, uint8_t from_ty, uint8_t to_ty)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    uint32_t res = val;
    if (from_ty != to_ty && val != none)
    {
        if (from_ty == WF_IR_TY_PTR && to_ty == WF_IR_TY_I64)
        {
            res = wf_promo_emit(out, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, 0u, val, none, none, 0u, 0u, 0u);
        }
        else if (from_ty == WF_IR_TY_I64 && to_ty == WF_IR_TY_PTR)
        {
            res = wf_promo_emit(out, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, val, none, none, 0u, 0u, 0u);
        }
        else if (from_ty == WF_IR_TY_PTR && to_ty == WF_IR_TY_F64)
        {
            const uint32_t bits = wf_promo_emit(out, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, 0u, val, none, none, 0u, 0u, 0u);
            res = wf_promo_emit(out, WF_IR_OP_BITCAST, WF_IR_TY_F64, 0u, bits, none, none, 0u, 0u, 0u);
        }
        else if (from_ty == WF_IR_TY_F64 && to_ty == WF_IR_TY_PTR)
        {
            const uint32_t bits = wf_promo_emit(out, WF_IR_OP_BITCAST, WF_IR_TY_I64, 0u, val, none, none, 0u, 0u, 0u);
            res = wf_promo_emit(out, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, bits, none, none, 0u, 0u, 0u);
        }
        else
        {
            res = wf_promo_emit(out, WF_IR_OP_BITCAST, to_ty, 0u, val, none, none, 0u, 0u, 0u);
        }
    }
    return res;
}

static BUSTER_WF_PROMO_WARM uint32_t wf_promo_emit_memset_val(WfPromoOut* out, uint8_t ty, uint8_t fill_byte)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint64_t pat64 = UINT64_C(0x0101010101010101) * (uint64_t)fill_byte;
    uint32_t res = none;
    switch (ty)
    {
        case WF_IR_TY_I1:
            res = wf_promo_emit_iconst(out, WF_IR_TY_I1, (uint64_t)(fill_byte & 1u));
            break;
        case WF_IR_TY_I8:
            res = wf_promo_emit_iconst(out, WF_IR_TY_I8, (uint64_t)fill_byte);
            break;
        case WF_IR_TY_I16:
            res = wf_promo_emit_iconst(out, WF_IR_TY_I16, pat64 & UINT64_C(0xFFFF));
            break;
        case WF_IR_TY_I32:
            res = wf_promo_emit_iconst(out, WF_IR_TY_I32, pat64 & UINT64_C(0xFFFFFFFF));
            break;
        case WF_IR_TY_I64:
            res = wf_promo_emit_iconst(out, WF_IR_TY_I64, pat64);
            break;
        case WF_IR_TY_PTR:
        {
            const uint32_t c = wf_promo_emit_iconst(out, WF_IR_TY_I64, pat64);
            res = wf_promo_emit(out, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, c, none, none, 0u, 0u, 0u);
            break;
        }
        case WF_IR_TY_F32:
            res = wf_promo_emit(out, WF_IR_OP_FCONST, WF_IR_TY_F32, 0u, none, none, none, pat64 & UINT64_C(0xFFFFFFFF),
                                0u, 0u);
            break;
        case WF_IR_TY_F64:
            res = wf_promo_emit(out, WF_IR_OP_FCONST, WF_IR_TY_F64, 0u, none, none, none, pat64, 0u, 0u);
            break;
        case WF_IR_TY_I128:
        {
            const uint32_t lo = wf_promo_emit_iconst(out, WF_IR_TY_I64, pat64);
            res = wf_promo_emit(out, WF_IR_OP_I128_MAKE, WF_IR_TY_I128, 0u, lo, lo, none, 0u, 0u, 0u);
            break;
        }
        case WF_IR_TY_F80:
        case WF_IR_TY_V128:
        case WF_IR_TY_V256:
        case WF_IR_TY_V512:
        {
            const uint32_t chunks = ty == WF_IR_TY_V512 ? 4u : ty == WF_IR_TY_V256 ? 2u : 1u;
            if (!out->oom && out->cp_count + chunks <= out->cp_cap)
            {
                const uint32_t idx = out->cp_count;
                for (uint32_t k = 0u; k < chunks; k += 1u)
                {
                    out->const_pool[idx + k] = (WfOptConst128){ .lo = pat64, .hi = pat64 };
                }
                out->cp_count += chunks;
                res = wf_promo_emit(out, WF_IR_OP_FCONST, ty, 0u, none, none, none, (uint64_t)idx, 0u, 0u);
            }
            else
            {
                out->oom = true;
            }
            break;
        }
        default:
            out->oom = true;
            break;
    }
    return res;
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

static inline BUSTER_WF_PROMO_COLD uint32_t wf_promo_read_piece(const WfPromoPiece* pieces, const uint32_t* cur_val,
                                           const uint32_t* piece_bb_gen, uint32_t cur_gen, uint32_t pi,
                                           bool bb0_has_preds)
{
    uint32_t v = BUSTER_WF_IR_VAL_NONE;
    if ((piece_bb_gen[pi] & UINT32_C(0x7FFFFFFF)) == cur_gen)
    {
        v = cur_val[pi];
    }
    else if (pieces[pi].home != UINT32_MAX)
    {
        if (cur_gen != 1u || bb0_has_preds)
        {
            v = BUSTER_WF_PROMO_HOME_TAG | pieces[pi].home;
        }
    }
    else if (pieces[pi].def_bb != UINT32_MAX)
    {
        v = pieces[pi].def_val;
    }
    return v;
}

static inline BUSTER_WF_PROMO_COLD void wf_promo_write_piece(const WfPromoPiece* pieces, uint32_t* cur_val, uint32_t* piece_bb_gen,
                                        uint32_t cur_gen, uint32_t* hw_dirty, uint32_t* hw_dirty_cnt, uint32_t pi,
                                        uint32_t val)
{
    const uint32_t dirty_gen = cur_gen | UINT32_C(0x80000000);
    if (piece_bb_gen[pi] != dirty_gen)
    {
        piece_bb_gen[pi] = dirty_gen;
        if (pieces[pi].home != UINT32_MAX)
        {
            hw_dirty[*hw_dirty_cnt] = pi;
            *hw_dirty_cnt += 1u;
        }
    }
    cur_val[pi] = val;
}

// Unpack a single ABI register part (raw_val:raw_ty covering [part_base, part_base + raw_bytes))
// into every promoted piece of dst_obj lying inside [dst_base + part_base, dst_base + part_lim).
static BUSTER_WF_PROMO_WARM void wf_promo_unpack_part(WfPromoOut* out, uint32_t raw_val, uint8_t raw_ty, uint32_t part_base,
                                 uint32_t part_lim, const WfPromoPiece* pieces, uint32_t p_first, uint32_t p_cnt,
                                 uint32_t dst_base, uint32_t* cur_val, uint32_t* piece_bb_gen, uint32_t cur_gen,
                                 uint32_t* hw_dirty, uint32_t* hw_dirty_cnt)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t raw_bytes = wf_ir_type_bytes(raw_ty);
    const uint8_t bits_ty = wf_promo_int_ty_for_bytes(raw_bytes);
    uint32_t bits_val = none;
    for (uint32_t k = 0u; k < p_cnt; k += 1u)
    {
        const uint32_t pi = p_first + k;
        const WfPromoPiece p = pieces[pi];
        if ((uint32_t)p.off >= dst_base + part_base && (uint32_t)p.off + (uint32_t)p.size <= dst_base + part_lim)
        {
            const uint32_t sub = (uint32_t)p.off - (dst_base + part_base);
            uint32_t v = none;
            if (sub == 0u && (uint32_t)p.size == raw_bytes && p.ty != WF_IR_TY_I1)
            {
                v = wf_promo_cast(out, raw_val, raw_ty, p.ty);
            }
            else
            {
                if (bits_val == none)
                {
                    bits_val = wf_promo_cast(out, raw_val, raw_ty, bits_ty);
                }
                uint32_t shifted = bits_val;
                if (sub != 0u)
                {
                    const uint32_t sh = wf_promo_emit_iconst(out, bits_ty, (uint64_t)(sub * 8u));
                    shifted = wf_promo_emit(out, WF_IR_OP_LSHR, bits_ty, 0u, bits_val, sh, none, 0u, 0u, 0u);
                }
                const uint8_t narrow_ty = p.ty == WF_IR_TY_I1 ? (uint8_t)WF_IR_TY_I1 : wf_promo_int_ty_for_bytes(p.size);
                const uint32_t narrow =
                    narrow_ty == bits_ty ? shifted
                                         : wf_promo_emit(out, WF_IR_OP_TRUNC, narrow_ty, 0u, shifted, none, none, 0u, 0u, 0u);
                v = p.ty == WF_IR_TY_I1 ? narrow : wf_promo_cast(out, narrow, narrow_ty, p.ty);
            }
            wf_promo_write_piece(pieces, cur_val, piece_bb_gen, cur_gen, hw_dirty, hw_dirty_cnt, pi, v);
        }
    }
}

// Pack snapshot pieces of src_obj lying inside [src_base + part_base, src_base + part_lim) into want_ty.
static BUSTER_WF_PROMO_WARM uint32_t wf_promo_pack_part(WfPromoOut* out, uint8_t want_ty, uint32_t part_base, uint32_t part_lim,
                                   const WfPromoPiece* pieces, uint32_t p_first, uint32_t p_cnt, uint32_t src_base,
                                   const uint32_t* snap_vals)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t want_bytes = wf_ir_type_bytes(want_ty);
    uint32_t single_idx = UINT32_MAX;
    uint32_t covered = 0u;
    for (uint32_t k = 0u; k < p_cnt; k += 1u)
    {
        const WfPromoPiece p = pieces[p_first + k];
        if ((uint32_t)p.off >= src_base + part_base && (uint32_t)p.off + (uint32_t)p.size <= src_base + part_lim)
        {
            single_idx = k;
            covered += 1u;
        }
    }
    uint32_t res = none;
    if (covered == 1u)
    {
        const WfPromoPiece p = pieces[p_first + single_idx];
        const uint32_t v = snap_vals[single_idx];
        if ((uint32_t)p.off == src_base + part_base && (uint32_t)p.size == want_bytes && p.ty != WF_IR_TY_I1)
        {
            res = v == none ? wf_promo_emit_undef(out, want_ty) : wf_promo_cast(out, v, p.ty, want_ty);
        }
    }
    if (res == none)
    {
        const uint8_t acc_ty = wf_promo_int_ty_for_bytes(want_bytes);
        const uint32_t acc_bytes = wf_ir_type_bytes(acc_ty);
        uint32_t acc = none;
        for (uint32_t k = 0u; k < p_cnt; k += 1u)
        {
            const WfPromoPiece p = pieces[p_first + k];
            const uint32_t v = snap_vals[k];
            if (v != none && (uint32_t)p.off >= src_base + part_base &&
                (uint32_t)p.off + (uint32_t)p.size <= src_base + part_lim)
            {
                const uint32_t sub = (uint32_t)p.off - (src_base + part_base);
                uint32_t iv = none;
                uint8_t iv_ty = WF_IR_TY_I8;
                if (p.ty == WF_IR_TY_I1)
                {
                    iv = wf_promo_emit(out, WF_IR_OP_ZEXT, acc_ty, 0u, v, none, none, 0u, 0u, 0u);
                    iv_ty = acc_ty;
                }
                else
                {
                    iv_ty = wf_promo_int_ty_for_bytes(p.size);
                    iv = wf_promo_cast(out, v, p.ty, iv_ty);
                    if (wf_ir_type_bytes(iv_ty) < acc_bytes)
                    {
                        iv = wf_promo_emit(out, WF_IR_OP_ZEXT, acc_ty, 0u, iv, none, none, 0u, 0u, 0u);
                        iv_ty = acc_ty;
                    }
                }
                if (sub != 0u)
                {
                    const uint32_t sh = wf_promo_emit_iconst(out, acc_ty, (uint64_t)(sub * 8u));
                    iv = wf_promo_emit(out, WF_IR_OP_SHL, acc_ty, 0u, iv, sh, none, 0u, 0u, 0u);
                }
                acc = acc == none ? iv : wf_promo_emit(out, WF_IR_OP_OR, acc_ty, 0u, acc, iv, none, 0u, 0u, 0u);
            }
        }
        res = acc == none ? wf_promo_emit_undef(out, want_ty) : wf_promo_cast(out, acc, acc_ty, want_ty);
    }
    return res;
}

// Pick ABI-compatible type for packing eightbyte PART of CLS from src_obj's pieces.
static BUSTER_WF_PROMO_WARM uint8_t wf_promo_pick_pack_ty(uint8_t cls, uint32_t part, uint32_t agg_sz, const WfPromoPiece* pieces,
                                     uint32_t p_first, uint32_t p_cnt, uint32_t src_base)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    const uint32_t rem = 8u * part < agg_sz ? agg_sz - 8u * part : 0u;
    const uint32_t lim = rem < 8u ? rem : 8u;
    uint8_t want = wf_promo_abi_part_ty(cls, part, agg_sz);
    if (kind == 1u)
    {
        uint32_t count = 0u;
        uint32_t idx = UINT32_MAX;
        for (uint32_t k = 0u; k < p_cnt; k += 1u)
        {
            const WfPromoPiece p = pieces[p_first + k];
            if ((uint32_t)p.off >= src_base + 8u * part && (uint32_t)p.off + (uint32_t)p.size <= src_base + 8u * part + lim)
            {
                idx = k;
                count += 1u;
            }
        }
        if (count == 1u)
        {
            const WfPromoPiece p = pieces[p_first + idx];
            if ((uint32_t)p.off == src_base + 8u * part && (uint32_t)p.size >= lim &&
                wf_promo_abi_ty_matches(cls, part, p.ty))
            {
                want = p.ty;
            }
        }
    }
    return want;
}

// Emit AGG_MAKE or AGG_MAKE2 right before a consuming CALL* or RET for a promoted AGG_LOAD snapshot.
static BUSTER_WF_PROMO_WARM uint32_t wf_promo_emit_agg_make(WfPromoOut* out, uint8_t cls, uint32_t agg_sz, const WfPromoPiece* pieces,
                                       uint32_t p_first, uint32_t p_cnt, uint32_t src_base, const uint32_t* snap_vals)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t k0 = wf_ir_abi_part(cls, 0u);
    const uint8_t k1 = wf_ir_abi_part(cls, 1u);
    uint32_t res = none;
    if (k0 != 0u && k1 != 0u)
    {
        const uint8_t t0 = wf_promo_pick_pack_ty(cls, 0u, agg_sz, pieces, p_first, p_cnt, src_base);
        const uint8_t t1 = wf_promo_pick_pack_ty(cls, 1u, agg_sz, pieces, p_first, p_cnt, src_base);
        const uint32_t v0 = wf_promo_pack_part(out, t0, 0u, 8u, pieces, p_first, p_cnt, src_base, snap_vals);
        const uint32_t v1 = wf_promo_pack_part(out, t1, 8u, agg_sz, pieces, p_first, p_cnt, src_base, snap_vals);
        res = wf_promo_emit(out, WF_IR_OP_AGG_MAKE2, WF_IR_TY_AGG, 0u, v0, v1, none, wf_ir_aux_pack(agg_sz, 0u), 0u, 0u);
    }
    else if (k0 == 0u && k1 != 0u)
    {
        const uint8_t t1 = wf_promo_pick_pack_ty(cls, 1u, agg_sz, pieces, p_first, p_cnt, src_base);
        const uint32_t v1 = wf_promo_pack_part(out, t1, 8u, agg_sz, pieces, p_first, p_cnt, src_base, snap_vals);
        res = wf_promo_emit(out, WF_IR_OP_AGG_MAKE, WF_IR_TY_AGG, 0u, v1, none, none, wf_ir_aux_pack(agg_sz, 8u), 0u, 0u);
    }
    else if (k0 != 0u)
    {
        const uint32_t pb = wf_ir_abi_part_bytes(cls);
        const uint8_t t0 = wf_promo_pick_pack_ty(cls, 0u, agg_sz, pieces, p_first, p_cnt, src_base);
        const uint32_t lim = pb > 8u ? pb : (agg_sz < 8u ? agg_sz : 8u);
        const uint32_t v0 = wf_promo_pack_part(out, t0, 0u, lim, pieces, p_first, p_cnt, src_base, snap_vals);
        res = wf_promo_emit(out, WF_IR_OP_AGG_MAKE, WF_IR_TY_AGG, 0u, v0, none, none, wf_ir_aux_pack(agg_sz, 0u), 0u, 0u);
    }
    else if (agg_sz <= 8u)
    {
        const uint8_t t0 = wf_promo_int_ty_for_bytes(agg_sz);
        const uint32_t v0 = wf_promo_pack_part(out, t0, 0u, agg_sz, pieces, p_first, p_cnt, src_base, snap_vals);
        res = wf_promo_emit(out, WF_IR_OP_AGG_MAKE, WF_IR_TY_AGG, 0u, v0, none, none, wf_ir_aux_pack(agg_sz, 0u), 0u, 0u);
    }
    else
    {
        const uint8_t t1 = wf_promo_int_ty_for_bytes(agg_sz - 8u);
        const uint32_t v0 = wf_promo_pack_part(out, WF_IR_TY_I64, 0u, 8u, pieces, p_first, p_cnt, src_base, snap_vals);
        const uint32_t v1 = wf_promo_pack_part(out, t1, 8u, agg_sz, pieces, p_first, p_cnt, src_base, snap_vals);
        res = wf_promo_emit(out, WF_IR_OP_AGG_MAKE2, WF_IR_TY_AGG, 0u, v0, v1, none, wf_ir_aux_pack(agg_sz, 0u), 0u, 0u);
    }
    return res;
}

static inline BUSTER_WF_PROMO_COLD uint32_t wf_promo_map_op(const uint32_t* val_map, uint32_t old_ni, uint32_t map_lim, uint32_t raw)
{
    uint32_t mapped = raw;
    if (BUSTER_LIKELY(raw < map_lim))
    {
        mapped = val_map[raw];
    }
    else if (raw != BUSTER_WF_IR_VAL_NONE)
    {
        mapped = raw >= old_ni ? (BUSTER_WF_PROMO_HOME_TAG | (raw - old_ni)) : (BUSTER_WF_PROMO_FWD_TAG | raw);
    }
    return mapped;
}

static inline BUSTER_WF_PROMO_COLD uint32_t wf_promo_resolve_final(const uint32_t* val_map, uint32_t new_ni, uint32_t raw)
{
    uint32_t v = raw;
    if (v != BUSTER_WF_IR_VAL_NONE && (v & BUSTER_WF_PROMO_TAG_MASK) != 0u)
    {
        while ((v & BUSTER_WF_PROMO_FWD_TAG) != 0u)
        {
            v = val_map[v & ~BUSTER_WF_PROMO_FWD_TAG];
        }
        if ((v & BUSTER_WF_PROMO_HOME_TAG) != 0u)
        {
            v = new_ni + (v & ~BUSTER_WF_PROMO_HOME_TAG);
        }
    }
    return v;
}

_Static_assert(sizeof(WfOptHomeWrite) == 8u && offsetof(WfOptHomeWrite, val) == 4u,
               "WfOptHomeWrite must be {home, val} for AVX-512 0xAAAA scan");

static inline BUSTER_WF_PROMO_COLD bool wf_promo_bit_get(const uint64_t* bits, uint32_t idx)
{
    return (bits[idx >> 6] & (UINT64_C(1) << (idx & 63u))) != 0u;
}

static inline BUSTER_WF_PROMO_COLD void wf_promo_bit_set(uint64_t* bits, uint32_t idx)
{
    bits[idx >> 6] |= UINT64_C(1) << (idx & 63u);
}

static inline BUSTER_WF_PROMO_COLD int32_t wf_promo_get_ptr(const uint64_t* ptr_bits, const uint16_t* ptr_obj, uint32_t old_ni, uint32_t v)
{
    return (ptr_bits != NULL && v < old_ni && wf_promo_bit_get(ptr_bits, v)) ? (int32_t)ptr_obj[v] : -1;
}

static inline BUSTER_WF_PROMO_COLD int32_t wf_promo_get_agg_slot(const uint64_t* agg_bits, const uint16_t* agg_idx, uint32_t old_ni,
                                            uint32_t v)
{
    return (agg_bits != NULL && v < old_ni && wf_promo_bit_get(agg_bits, v)) ? (int32_t)agg_idx[v] : -1;
}

static inline BUSTER_WF_PROMO_COLD int32_t wf_promo_get_agg_obj(const uint64_t* agg_bits, const uint16_t* agg_idx,
                                           const WfPromoAggSlot* agg_slots, uint32_t old_ni, uint32_t v)
{
    return (agg_bits != NULL && v < old_ni && wf_promo_bit_get(agg_bits, v)) ? (int32_t)agg_slots[agg_idx[v]].obj : -1;
}

// unpack_ok[] states: 0 = dead, 1 = cand, 255 = confirmed hit, 2..254 = assigned Pass-4 slot (val - 2, or unpack_slot_map[v] when > 253).
static inline BUSTER_WF_PROMO_COLD int32_t wf_promo_get_unpack_slot(const uint8_t* unpack_ok, const uint16_t* unpack_slot_map,
                                               uint32_t old_ni, uint32_t v)
{
    int32_t slot = -1;
    if (unpack_ok != NULL && v < old_ni)
    {
        const uint8_t u = unpack_ok[v];
        if (unpack_slot_map != NULL)
        {
            if (u == 254u)
            {
                slot = (int32_t)unpack_slot_map[v];
            }
        }
        else if (u >= 2u && u <= 254u)
        {
            slot = (int32_t)(u - 2u);
        }
    }
    return slot;
}

static inline BUSTER_WF_PROMO_COLD void wf_promo_kill_obj(WfPromoObj* objs, uint32_t* alive_count, int32_t aid)
{
    if (aid >= 0 && objs[aid].alive != 0u)
    {
        objs[aid].alive = 0u;
        *alive_count -= 1u;
    }
}

static inline BUSTER_WF_PROMO_COLD void wf_promo_clear_unpack(uint8_t* unpack_ok, uint32_t* unpack_cand_count, uint32_t* unpacked_hit,
                                         uint32_t old_ni, uint32_t v)
{
    if (unpack_ok != NULL && v < old_ni && unpack_ok[v] != 0u)
    {
        if (unpack_ok[v] == 255u)
        {
            *unpacked_hit -= 1u;
        }
        unpack_ok[v] = 0u;
        *unpack_cand_count -= 1u;
    }
}

static inline BUSTER_WF_PROMO_COLD void wf_promo_mark_unpack_hit(uint8_t* unpack_ok, uint32_t* unpacked_hit, uint32_t v)
{
    if (unpack_ok[v] == 1u)
    {
        unpack_ok[v] = 255u;
        *unpacked_hit += 1u;
    }
}

static inline BUSTER_WF_PROMO_COLD int32_t wf_promo_bsearch_cand(const uint32_t* cand_iid, uint32_t cand_count, uint32_t v)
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

// AVX-512 16-wide exact/bloom 1024-bit vpermi2b filter killing tracked pointers in call_args / phi_args.
static BUSTER_WF_PROMO_WARM void wf_promo_kill_ptrs_u32(const uint32_t* arr, uint32_t n, const uint64_t* ptr_bits,
                                                        const uint16_t* ptr_obj, WfPromoObj* objs,
                                                        uint32_t* alive_count, uint32_t min_p, uint32_t span)
{
    const __m512i v_min = _mm512_set1_epi32((int)min_p);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    const __m512i v_one = _mm512_set1_epi32(1);
    const __m512i v_7 = _mm512_set1_epi32(7);
    __m512i v_pbase = _mm512_setzero_si512();
    __m512i v_pb_lo = _mm512_setzero_si512();
    __m512i v_pb_hi = _mm512_setzero_si512();
    const bool exact = wf_promo_load_vec1024(ptr_bits, min_p, min_p + span, NULL, &v_pbase, &v_pb_lo, &v_pb_hi);
    uint32_t i = 0u;
    for (; i + 16u <= n && *alive_count != 0u; i += 16u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(arr + i));
        const __mmask16 in_m = _mm512_mask_cmple_epu32_mask((__mmask16)0xFFFFu, _mm512_sub_epi32(v, v_min), v_span);
        const __m512i rel = _mm512_sub_epi32(v, v_pbase);
        const __m512i bytes = _mm512_permutex2var_epi8(v_pb_lo, _mm512_srli_epi32(rel, 3), v_pb_hi);
        const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
        uint32_t m = (uint32_t)_mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
        while (BUSTER_UNLIKELY(m != 0u))
        {
            const uint32_t val = arr[i + (uint32_t)_tzcnt_u32(m)];
            if (exact || wf_promo_bit_get(ptr_bits, val))
            {
                wf_promo_kill_obj(objs, alive_count, (int32_t)ptr_obj[val]);
            }
            m = _blsr_u32(m);
        }
    }
    for (; i < n && *alive_count != 0u; i += 1u)
    {
        const uint32_t val = arr[i];
        if (val >= min_p && val - min_p <= span && wf_promo_bit_get(ptr_bits, val))
        {
            wf_promo_kill_obj(objs, alive_count, (int32_t)ptr_obj[val]);
        }
    }
}

// AVX-512 8-wide exact/bloom 1024-bit vpermi2b filter killing tracked pointers in home_writes[].val.
static BUSTER_WF_PROMO_WARM void wf_promo_kill_ptrs_hw(const WfOptHomeWrite* hw, uint32_t n, const uint64_t* ptr_bits,
                                                       const uint16_t* ptr_obj, WfPromoObj* objs,
                                                       uint32_t* alive_count, uint32_t min_p, uint32_t span)
{
    const __m512i v_min = _mm512_set1_epi32((int)min_p);
    const __m512i v_span = _mm512_set1_epi32((int)span);
    const __m512i v_one = _mm512_set1_epi32(1);
    const __m512i v_7 = _mm512_set1_epi32(7);
    __m512i v_pbase = _mm512_setzero_si512();
    __m512i v_pb_lo = _mm512_setzero_si512();
    __m512i v_pb_hi = _mm512_setzero_si512();
    const bool exact = wf_promo_load_vec1024(ptr_bits, min_p, min_p + span, NULL, &v_pbase, &v_pb_lo, &v_pb_hi);
    uint32_t i = 0u;
    for (; i + 8u <= n && *alive_count != 0u; i += 8u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(hw + i));
        const __mmask16 in_m = _mm512_mask_cmple_epu32_mask((__mmask16)0xAAAAu, _mm512_sub_epi32(v, v_min), v_span);
        const __m512i rel = _mm512_sub_epi32(v, v_pbase);
        const __m512i bytes = _mm512_permutex2var_epi8(v_pb_lo, _mm512_srli_epi32(rel, 3), v_pb_hi);
        const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
        uint32_t m = (uint32_t)_mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
        while (BUSTER_UNLIKELY(m != 0u))
        {
            const uint32_t val = hw[i + ((uint32_t)_tzcnt_u32(m) >> 1)].val;
            if (exact || wf_promo_bit_get(ptr_bits, val))
            {
                wf_promo_kill_obj(objs, alive_count, (int32_t)ptr_obj[val]);
            }
            m = _blsr_u32(m);
        }
    }
    for (; i < n && *alive_count != 0u; i += 1u)
    {
        const uint32_t val = hw[i].val;
        if (val >= min_p && val - min_p <= span && wf_promo_bit_get(ptr_bits, val))
        {
            wf_promo_kill_obj(objs, alive_count, (int32_t)ptr_obj[val]);
        }
    }
}

// Fast 2-instruction/ZMM AVX-512 check for any WF_IR_OP_AGG_STORE in the function.
static BUSTER_WF_PROMO_WARM bool wf_promo_has_agg_store(const WfOptFunc* fn)
{
    const WfOptInst* const insts = fn->insts;
    const uint32_t n = fn->inst_count;
    const __m512i v_opmask = _mm512_set1_epi32(0xFF);
    const __m512i v_as = _mm512_set1_epi32((int)WF_IR_OP_AGG_STORE);
    bool found = false;
    uint32_t i = 0u;
    for (; i + 4u <= n && !found; i += 4u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(insts + i));
        found = _mm512_mask_cmpeq_epi32_mask((__mmask16)0x1111u, _mm512_and_si512(v, v_opmask), v_as) != 0u;
    }
    for (; i < n && !found; i += 1u)
    {
        found = insts[i].op == WF_IR_OP_AGG_STORE;
    }
    return found;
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

static BUSTER_WF_PROMO_SCAL_WARM uint8_t wf_promo_canon_ty(uint32_t ty_mask, uint32_t off, uint32_t width, uint8_t abi_hints, uint64_t fn_isa)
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
    else if (width == 64u && (wf_ir_type_isa(WF_IR_TY_V512) & ~fn_isa) == 0u)
    {
        ty = WF_IR_TY_V512;
    }
    else if (width == 32u && (wf_ir_type_isa(WF_IR_TY_V256) & ~fn_isa) == 0u)
    {
        ty = WF_IR_TY_V256;
    }
    else if (width == 16u)
    {
        ty = WF_IR_TY_V128;
    }
    else if (width == 8u && ((off == 0u && (abi_hints & 1u) != 0u) || (off == 8u && (abi_hints & 2u) != 0u)))
    {
        ty = WF_IR_TY_F64;
    }
    else if (width == 4u && ((off == 0u && (abi_hints & 1u) != 0u) || (off == 8u && (abi_hints & 2u) != 0u)))
    {
        ty = WF_IR_TY_F32;
    }
    else
    {
        ty = wf_promo_int_ty_for_bytes(width);
    }
    return ty;
}

static BUSTER_WF_PROMO_WARM void wf_promo_note_abi_hints(WfPromoObj* o, uint32_t off, uint32_t sz, uint8_t cls)
{
    if (off == 0u)
    {
        o->abi_hints |= (wf_ir_abi_part(cls, 0u) == 2u) ? 1u : 0u;
        o->abi_hints |= (wf_ir_abi_part(cls, 1u) == 2u) ? 2u : 0u;
        o->abi_hints |= (cls == WF_IR_ABI_VEC16 && sz == 16u) ? 4u : 0u;
        o->abi_hints |= (cls == WF_IR_ABI_VEC32 && sz == 32u) ? 8u : 0u;
        o->abi_hints |= (cls == WF_IR_ABI_VEC64 && sz == 64u) ? 16u : 0u;
    }
}

// Get ABI class for argument ARG_K of call row CALL_IID (WF_IR_ABI_NONE if not described).
static BUSTER_WF_PROMO_WARM uint8_t wf_promo_call_arg_abi(const WfOptFunc* fn, uint32_t call_iid, uint32_t arg_k)
{
    uint8_t cls = WF_IR_ABI_NONE;
    const uint32_t at = fn->aux[call_iid].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
    if (at != 0u)
    {
        const uint32_t off = wf_ir_aux_lo(fn->aux[call_iid].imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(fn->aux[call_iid].imm_u64);
        uint32_t desc = (at - 1u) + (fn->insts[call_iid].ty == WF_IR_TY_AGG ? 1u : 0u);
        for (uint32_t k = 0u; k < cnt && k <= arg_k; k += 1u)
        {
            const uint32_t av = fn->call_args[off + k];
            if (wf_promo_val_ty(fn, av) == WF_IR_TY_AGG)
            {
                if (k == arg_k && desc < fn->const_pool_count)
                {
                    cls = (uint8_t)fn->const_pool[desc].hi;
                }
                desc += 1u;
            }
        }
    }
    return cls;
}

static BUSTER_WF_PROMO_WARM uint8_t wf_promo_call_ret_abi(const WfOptFunc* fn, uint32_t call_iid)
{
    const uint32_t at = fn->aux[call_iid].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
    return (fn->insts[call_iid].ty == WF_IR_TY_AGG && at != 0u && at - 1u < fn->const_pool_count)
               ? (uint8_t)fn->const_pool[at - 1u].hi
               : (uint8_t)WF_IR_ABI_NONE;
}

// Find piece index inside object O covering [off, off + size), or UINT32_MAX if none.
static BUSTER_WF_PROMO_WARM uint32_t wf_promo_find_piece(const WfPromoPiece* pieces, const WfPromoObj* o, uint32_t off,
                                                         uint32_t size)
{
    uint32_t found = UINT32_MAX;
    for (uint32_t k = 0u; k < (uint32_t)o->piece_count && found == UINT32_MAX; k += 1u)
    {
        const WfPromoPiece p = pieces[o->piece_first + k];
        if ((uint32_t)p.off == off && (uint32_t)p.size == size)
        {
            found = o->piece_first + k;
        }
    }
    return found;
}

// Compute 1-bit per-instruction snapshot flags for promoted home-backed loads in [min_hl, max_hl] used cross-block,
// by PHI/PHI2, by CALL args, by home_writes, or by a block terminator. Uses flat 1024-bit vpermi2b exact/bloom scans.
static BUSTER_WF_PROMO_WARM void wf_promo_compute_use_flags_cold(const WfOptFunc* fn, uint32_t min_hl, uint32_t max_hl,
                                                                 const uint64_t* home_load_bits,
                                                                 uint64_t* use_flag_bits, bool blocks_seq)
{
    const WfOptInst* const insts = fn->insts;
    const uint32_t old_ni = fn->inst_count;
    const uint32_t old_nb = fn->block_count;
    const uint32_t span_hl = max_hl - min_hl;
    const __m512i v_min_hl = _mm512_set1_epi32((int)min_hl);
    const __m512i v_span_hl = _mm512_set1_epi32((int)span_hl);
    const __m512i v_one = _mm512_set1_epi32(1);
    const __m512i v_7 = _mm512_set1_epi32(7);
    __m512i v_hl_base = _mm512_setzero_si512();
    __m512i v_hl_lo = _mm512_setzero_si512();
    __m512i v_hl_hi = _mm512_setzero_si512();
    const bool fast_hl = wf_promo_load_vec1024(home_load_bits, min_hl, max_hl, NULL, &v_hl_base, &v_hl_lo, &v_hl_hi);

    const uint32_t nphi = fn->phi_arg_count;
    const uint32_t* const phi_args = fn->phi_args;
    for (uint32_t k = 0u; k < nphi; k += 1u)
    {
        const uint32_t v = phi_args[k];
        if ((uint32_t)(v - min_hl) <= span_hl && wf_promo_bit_get(home_load_bits, v))
        {
            wf_promo_bit_set(use_flag_bits, v);
        }
    }

    const uint32_t ncall = fn->call_arg_count;
    const uint32_t* const call_args = fn->call_args;
    uint32_t ck = 0u;
    for (; ck + 16u <= ncall; ck += 16u)
    {
        const __m512i cv = _mm512_loadu_si512((const void*)(call_args + ck));
        const __mmask16 in_m =
            _mm512_mask_cmple_epu32_mask((__mmask16)0xFFFFu, _mm512_sub_epi32(cv, v_min_hl), v_span_hl);
        const __m512i rel = _mm512_sub_epi32(cv, v_hl_base);
        const __m512i bytes = _mm512_permutex2var_epi8(v_hl_lo, _mm512_srli_epi32(rel, 3), v_hl_hi);
        const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
        uint32_t hm = (uint32_t)_mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
        while (BUSTER_UNLIKELY(hm != 0u))
        {
            const uint32_t v = call_args[ck + (uint32_t)_tzcnt_u32(hm)];
            hm = _blsr_u32(hm);
            if (fast_hl || wf_promo_bit_get(home_load_bits, v))
            {
                wf_promo_bit_set(use_flag_bits, v);
            }
        }
    }
    for (; ck < ncall; ck += 1u)
    {
        const uint32_t v = call_args[ck];
        if ((uint32_t)(v - min_hl) <= span_hl && wf_promo_bit_get(home_load_bits, v))
        {
            wf_promo_bit_set(use_flag_bits, v);
        }
    }

    const uint32_t nhw = fn->home_write_count;
    const WfOptHomeWrite* const hws = fn->home_writes;
    uint32_t hk = 0u;
    for (; hk + 8u <= nhw; hk += 8u)
    {
        const __m512i hv = _mm512_loadu_si512((const void*)(hws + hk));
        const __mmask16 in_m =
            _mm512_mask_cmple_epu32_mask((__mmask16)0xAAAAu, _mm512_sub_epi32(hv, v_min_hl), v_span_hl);
        const __m512i rel = _mm512_sub_epi32(hv, v_hl_base);
        const __m512i bytes = _mm512_permutex2var_epi8(v_hl_lo, _mm512_srli_epi32(rel, 3), v_hl_hi);
        const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
        uint32_t hm = (uint32_t)_mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
        while (BUSTER_UNLIKELY(hm != 0u))
        {
            const uint32_t v = hws[hk + ((uint32_t)_tzcnt_u32(hm) >> 1)].val;
            hm = _blsr_u32(hm);
            if (fast_hl || wf_promo_bit_get(home_load_bits, v))
            {
                wf_promo_bit_set(use_flag_bits, v);
            }
        }
    }
    for (; hk < nhw; hk += 1u)
    {
        const uint32_t v = hws[hk].val;
        if ((uint32_t)(v - min_hl) <= span_hl && wf_promo_bit_get(home_load_bits, v))
        {
            wf_promo_bit_set(use_flag_bits, v);
        }
    }

    uint32_t cur_b = 0u;
    uint32_t cur_b0 = old_nb != 0u ? fn->blocks[0].inst_off : 0u;
    uint32_t cur_b1 = old_nb != 0u ? cur_b0 + fn->blocks[0].inst_count : 0u;
    uint32_t j = 0u;
    for (; j + 4u <= old_ni; j += 4u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(insts + j));
        const __mmask16 in_rng =
            _mm512_mask_cmple_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v, v_min_hl), v_span_hl);
        const __m512i rel = _mm512_sub_epi32(v, v_hl_base);
        const __m512i bytes = _mm512_permutex2var_epi8(v_hl_lo, _mm512_srli_epi32(rel, 3), v_hl_hi);
        const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
        uint32_t hit = (uint32_t)_mm512_mask_test_epi32_mask(in_rng, bytes, bmsk);
        if (BUSTER_UNLIKELY(hit != 0u))
        {
            while (hit != 0u)
            {
                const uint32_t bit = (uint32_t)_tzcnt_u32(hit);
                hit = _blsr_u32(hit);
                const uint32_t id = j + (bit >> 2);
                const uint32_t fld = bit & 3u;
                const WfOptInst in = insts[id];
                const uint8_t nib = wf_promo_op_rm_nibble[in.op < WF_IR_OP_COUNT ? in.op : 0u];
                if ((nib & (1u << fld)) != 0u)
                {
                    const uint32_t val = fld == 1u ? in.op0 : (fld == 2u ? in.op1 : in.op2);
                    if (fast_hl || wf_promo_bit_get(home_load_bits, val))
                    {
                        if (blocks_seq)
                        {
                            while (cur_b + 1u < old_nb && id >= cur_b1)
                            {
                                cur_b += 1u;
                                cur_b0 = fn->blocks[cur_b].inst_off;
                                cur_b1 = cur_b0 + fn->blocks[cur_b].inst_count;
                            }
                        }
                        if (!blocks_seq || val < cur_b0 || val >= cur_b1 || in.op == WF_IR_OP_PHI2 ||
                            wf_ir_op_is_terminator(in.op))
                        {
                            wf_promo_bit_set(use_flag_bits, val);
                        }
                    }
                }
            }
        }
    }
    for (; j < old_ni; j += 1u)
    {
        const WfOptInst in = insts[j];
        const uint8_t nib = wf_promo_op_rm_nibble[in.op < WF_IR_OP_COUNT ? in.op : 0u];
        if (nib != 0u)
        {
            if (blocks_seq)
            {
                while (cur_b + 1u < old_nb && j >= cur_b1)
                {
                    cur_b += 1u;
                    cur_b0 = fn->blocks[cur_b].inst_off;
                    cur_b1 = cur_b0 + fn->blocks[cur_b].inst_count;
                }
            }
            const bool force = !blocks_seq || in.op == WF_IR_OP_PHI2 || wf_ir_op_is_terminator(in.op);
            if ((nib & 0x2u) != 0u && (uint32_t)(in.op0 - min_hl) <= span_hl &&
                (force || in.op0 < cur_b0 || in.op0 >= cur_b1) && wf_promo_bit_get(home_load_bits, in.op0))
            {
                wf_promo_bit_set(use_flag_bits, in.op0);
            }
            if ((nib & 0x4u) != 0u && (uint32_t)(in.op1 - min_hl) <= span_hl &&
                (force || in.op1 < cur_b0 || in.op1 >= cur_b1) && wf_promo_bit_get(home_load_bits, in.op1))
            {
                wf_promo_bit_set(use_flag_bits, in.op1);
            }
            if ((nib & 0x8u) != 0u && (uint32_t)(in.op2 - min_hl) <= span_hl &&
                (force || in.op2 < cur_b0 || in.op2 >= cur_b1) && wf_promo_bit_get(home_load_bits, in.op2))
            {
                wf_promo_bit_set(use_flag_bits, in.op2);
            }
        }
    }
}

static inline BUSTER_WF_PROMO_COLD bool wf_promo_size_ok(uint32_t sz, bool scalar_only)
{
    return scalar_only ? (sz >= 1u && sz <= 16u && (sz & (sz - 1u)) == 0u)
                       : (sz >= 1u && sz <= BUSTER_WF_PROMO_MAX_OBJ_BYTES);
}

static BUSTER_WF_PROMO_SCAL_WARM uint32_t wf_promo_next_late_ptradd_avx512(const WfOptInst* insts, uint32_t start,
                                                                      uint32_t old_ni, uint32_t late_id,
                                                                      uint32_t* out_hits)
{
    const __m512i v_op_mask = _mm512_set1_epi32(0xFF);
    const __m512i v_ptradd = _mm512_set1_epi32((int)WF_IR_OP_PTRADD);
    const __m512i v_late_id = _mm512_set1_epi32((int)late_id);
    uint32_t hits = 0u;
    uint32_t i = start;
    for (; i + 4u <= old_ni; i += 4u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(insts + i));
        const __mmask16 m_pa =
            _mm512_mask_cmpeq_epi32_mask((__mmask16)0x1111u, _mm512_and_si512(v, v_op_mask), v_ptradd);
        hits = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)((uint32_t)m_pa << 1), v, v_late_id);
        if (BUSTER_UNLIKELY(hits != 0u))
        {
            break;
        }
    }
    *out_hits = hits;
    return i;
}

// Compact zero-spill AVX-512 scanner for Pass 1b: defers op_rm LUT and bloom gather verification to rare hits.
static BUSTER_WF_PROMO_WARM uint32_t wf_promo_pass1b_next_hit_avx512(
    const WfOptInst* insts, uint32_t start, uint32_t old_ni, const uint64_t* hot_bits, const uint64_t* hot_bloom,
    uint32_t min_hot_id, uint32_t max_hot_id, bool fast_hot_vec, uint8_t call_mode, uint32_t* out_hit_mask)
{
    const bool has_hot = min_hot_id <= max_hot_id;
    const __m512i v_min_hot = _mm512_set1_epi32((int)(has_hot ? min_hot_id : 0u));
    const __m512i v_span_hot = _mm512_set1_epi32((int)(has_hot ? (max_hot_id - min_hot_id) : 0u));
    const __m512i v_one = _mm512_set1_epi32(1);
    const __m512i v_7 = _mm512_set1_epi32(7);
    const __m512i v_31 = _mm512_set1_epi32(31);
    const __m512i v_zero = _mm512_setzero_si512();
    const uint32_t hot_base = has_hot && fast_hot_vec ? (min_hot_id & ~63u) : 0u;
    const __m512i v_hot_base = _mm512_set1_epi32((int)hot_base);
    const uint8_t* const hb =
        has_hot ? (fast_hot_vec ? (const uint8_t*)(hot_bits + (hot_base >> 6)) : (const uint8_t*)hot_bloom) : NULL;
    const __m512i v_hot_lo = hb != NULL ? _mm512_loadu_si512((const void*)hb) : v_zero;
    const __m512i v_hot_hi = hb != NULL ? _mm512_loadu_si512((const void*)(hb + 64u)) : v_zero;
    const __m512i v_op_mask = _mm512_set1_epi32(0xFF);
    const __m512i v_opty_mask = _mm512_set1_epi32(0xFFFF);
    const __m512i v_call = _mm512_set1_epi32((int)WF_IR_OP_CALL);
    const __m512i v_call_agg = _mm512_set1_epi32((int)WF_IR_OP_CALL | ((int)WF_IR_TY_AGG << 8));
    const __m512i v_two = _mm512_set1_epi32(2);
    const __m512i v_rm_lo = _mm512_load_si512((const void*)wf_promo_op_rm_nibble);
    const __m512i v_rm_hi = _mm512_load_si512((const void*)(wf_promo_op_rm_nibble + 64u));
    const __m512i v_op_shuf = _mm512_broadcast_i32x4(
        _mm_setr_epi32((int)0x80808080u, (int)0x80808000u, (int)0x80808000u, (int)0x80808000u));
    const __m512i v_lane_bit = _mm512_broadcast_i32x4(_mm_setr_epi32(0, 2, 4, 8));
    uint32_t hit_mask = 0u;
    uint32_t i = start;
    for (; i + 4u <= old_ni; i += 4u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(insts + i));
        uint32_t hm = 0u;
        if (has_hot)
        {
            const __mmask16 in_m =
                _mm512_mask_cmple_epu32_mask((__mmask16)0xEEEEu, _mm512_sub_epi32(v, v_min_hot), v_span_hot);
            const __m512i rel = _mm512_sub_epi32(v, v_hot_base);
            const __m512i bytes = _mm512_permutex2var_epi8(v_hot_lo, _mm512_srli_epi32(rel, 3), v_hot_hi);
            const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
            __mmask16 cand_m = _mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
            if (BUSTER_UNLIKELY(cand_m != 0u))
            {
                const __m512i v_ops = _mm512_shuffle_epi8(v, v_op_shuf);
                const __m512i v_nib = _mm512_permutex2var_epi8(v_rm_lo, v_ops, v_rm_hi);
                cand_m = _mm512_mask_test_epi32_mask(cand_m, v_nib, v_lane_bit);
                if (cand_m != 0u && !fast_hot_vec)
                {
                    const __m512i widx = _mm512_srli_epi32(v, 5);
                    const __m512i gbmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(v, v_31));
                    const __m512i w = _mm512_mask_i32gather_epi32(v_zero, cand_m, widx, (const void*)hot_bits, 4);
                    cand_m = _mm512_mask_test_epi32_mask(cand_m, w, gbmsk);
                }
                hm = (uint32_t)cand_m;
            }
        }
        if (call_mode != 0u)
        {
            if (call_mode == 2u)
            {
                const __m512i vop = _mm512_and_si512(v, v_op_mask);
                hm |= (uint32_t)_mm512_mask_cmple_epu32_mask((__mmask16)0x1111u, _mm512_sub_epi32(vop, v_call), v_two);
            }
            else
            {
                const __m512i vopty = _mm512_and_si512(v, v_opty_mask);
                hm |= (uint32_t)_mm512_mask_cmple_epu32_mask((__mmask16)0x1111u, _mm512_sub_epi32(vopty, v_call_agg),
                                                             v_one);
            }
        }
        if (BUSTER_UNLIKELY(hm != 0u))
        {
            hit_mask = hm;
            break;
        }
    }
    *out_hit_mask = hit_mask;
    return i;
}

// Outlined body for functions that actually have >= 1 surviving candidate or unpackable aggregate (#6315, #5759).
// Returns false only if SCRATCH ran out of space so the caller can retry on fallback_scratch.
static BUSTER_WF_PROMO_OZ bool wf_opt_promote_func_body(WfOptModule* mod, WfOptFunc* fn, WfOptIrArena* scratch,
                                                        const WfOptSsaBuilder* ssa_hint, uint32_t late_id,
                                                        uint32_t late_small_count, uint32_t cand_count,
                                                        const uint32_t* stack_iid, const uint8_t* stack_sz,
                                                        uint64_t alive_mask, bool has_agg_param, bool scalar_only,
                                                        bool* out_rewrote)
{
    bool scratch_ok = true;
    *out_rewrote = false;
    {
        const size_t scratch_saved = scratch->used;
        const uint32_t old_ni = fn->inst_count;
        const uint32_t old_nb = fn->block_count;
        const uint32_t old_nh = fn->home_count;
        const uint32_t none = BUSTER_WF_IR_VAL_NONE;
        const WfOptInst* const insts = fn->insts;
        const WfOptInstAux* const aux = fn->aux;
        const uint32_t bit_words = (old_ni + 63u) >> 6;
        const uint32_t sentinel_bit = bit_words << 6;
        const bool has_late_subs = late_id != none && late_small_count != 0u && ssa_hint != NULL;
        const uint32_t base_nobj = stack_iid != NULL ? (uint32_t)__builtin_popcountll(alive_mask) : cand_count;
        const uint32_t nobj = base_nobj + late_small_count;

        WfPromoObj* objs = NULL;
        uint64_t* ptr_bits = NULL;
        uint16_t* ptr_obj = NULL;
        uint8_t* ptr_off = NULL;
        uint32_t* ty_masks = NULL;
        uint64_t* const hot_bits =
            (uint64_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)bit_words + 16u) * sizeof(uint64_t), 64u);
        uint64_t* const special_bits =
            (uint64_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)bit_words + 1u) * sizeof(uint64_t), 64u);
        bool ok = hot_bits != NULL && special_bits != NULL;
        if (ok && nobj > 0u)
        {
            objs = (WfPromoObj*)wf_opt_ir_arena_zalloc(scratch, (size_t)nobj * sizeof(WfPromoObj), 64u);
            ptr_bits = (uint64_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)bit_words + 16u) * sizeof(uint64_t), 64u);
            ptr_obj = (uint16_t*)wf_opt_ir_arena_alloc(scratch, (size_t)old_ni * sizeof(uint16_t), 64u);
            ptr_off = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)old_ni, 64u);
            ok = objs != NULL && ptr_bits != NULL && ptr_obj != NULL && ptr_off != NULL;
        }
        scratch_ok = ok;

        if (ok)
        {
            uint32_t alive_count = 0u;
            uint32_t min_ptr_id = UINT32_MAX;
            uint32_t max_ptr_id = 0u;
            uint32_t derived_ptr_count = 0u;
            uint32_t first_late_obj = base_nobj;
            int16_t sub_to_obj[2048];
            if (nobj > 0u)
            {
                uint32_t oi = 0u;
                if (stack_iid != NULL)
                {
                    uint64_t m = alive_mask;
                    while (m != 0u)
                    {
                        const uint32_t k = (uint32_t)_tzcnt_u64(m);
                        const uint32_t iid = stack_iid[k];
                        objs[oi].alloca_iid = iid;
                        objs[oi].size = stack_sz[k];
                        objs[oi].alive = 1u;
                        objs[oi].split_pts = UINT64_C(1);
                        wf_promo_bit_set(ptr_bits, iid);
                        wf_promo_bit_set(special_bits, iid);
                        ptr_obj[iid] = (uint16_t)oi;
                        ptr_off[iid] = 0u;
                        if (iid < min_ptr_id)
                        {
                            min_ptr_id = iid;
                        }
                        if (iid > max_ptr_id)
                        {
                            max_ptr_id = iid;
                        }
                        oi += 1u;
                        m = _blsr_u64(m);
                    }
                }
                else if (base_nobj > 0u)
                {
                    const WfOptBlock blk0 = fn->blocks[0];
                    for (uint32_t i = blk0.inst_off; i < blk0.inst_off + blk0.inst_count && oi < base_nobj; i += 1u)
                    {
                        if (i != late_id && insts[i].op == WF_IR_OP_ALLOCA && insts[i].op0 == none)
                        {
                            const uint32_t sz = wf_ir_aux_lo(aux[i].imm_u64);
                            if (wf_promo_size_ok(sz, scalar_only))
                            {
                                objs[oi].alloca_iid = i;
                                objs[oi].size = (uint8_t)sz;
                                objs[oi].alive = 1u;
                                objs[oi].split_pts = UINT64_C(1);
                                wf_promo_bit_set(ptr_bits, i);
                                wf_promo_bit_set(special_bits, i);
                                ptr_obj[i] = (uint16_t)oi;
                                ptr_off[i] = 0u;
                                if (i < min_ptr_id)
                                {
                                    min_ptr_id = i;
                                }
                                if (i > max_ptr_id)
                                {
                                    max_ptr_id = i;
                                }
                                oi += 1u;
                            }
                        }
                    }
                }
                first_late_obj = oi;
                if (has_late_subs)
                {
                    const uint32_t lcnt = ssa_hint->late_sub_count;
                    for (uint32_t k = 0u; k < lcnt; k += 1u)
                    {
                        const uint32_t lsz = ssa_hint->late_sub[64u + k];
                        if (wf_promo_size_ok(lsz, scalar_only) && oi < nobj)
                        {
                            sub_to_obj[k] = (int16_t)oi;
                            objs[oi].alloca_iid = none;
                            objs[oi].size = (uint8_t)lsz;
                            objs[oi].alive = 1u;
                            objs[oi].split_pts = UINT64_C(1);
                            oi += 1u;
                        }
                        else
                        {
                            sub_to_obj[k] = -1;
                        }
                    }
                    if (sub_to_obj[0] >= 0)
                    {
                        wf_promo_bit_set(ptr_bits, late_id);
                        ptr_obj[late_id] = (uint16_t)sub_to_obj[0];
                        ptr_off[late_id] = 0u;
                        if (late_id < min_ptr_id)
                        {
                            min_ptr_id = late_id;
                        }
                        if (late_id > max_ptr_id)
                        {
                            max_ptr_id = late_id;
                        }
                        derived_ptr_count += 1u;
                    }
                }
                alive_count = oi;
                if (stack_iid == NULL && first_late_obj > 0u && min_ptr_id <= max_ptr_id)
                {
                    const uint32_t span = max_ptr_id - min_ptr_id;
                    if (fn->call_arg_count != 0u)
                    {
                        wf_promo_kill_ptrs_u32(fn->call_args, fn->call_arg_count, ptr_bits, ptr_obj, objs,
                                               &alive_count, min_ptr_id, span);
                    }
                    if (alive_count != 0u && fn->phi_arg_count != 0u)
                    {
                        wf_promo_kill_ptrs_u32(fn->phi_args, fn->phi_arg_count, ptr_bits, ptr_obj, objs,
                                               &alive_count, min_ptr_id, span);
                    }
                    if (alive_count != 0u && fn->home_write_count != 0u)
                    {
                        wf_promo_kill_ptrs_hw(fn->home_writes, fn->home_write_count, ptr_bits, ptr_obj, objs,
                                              &alive_count, min_ptr_id, span);
                    }
                }

                // Pass 1a: AVX-512 provenance propagation through PTRADD and PTR BITCAST.
                // In scalar_only mode, only direct constant-offset PTRADD(late_id, iconst) sub-object pointers
                // can survive; any further PTRADD/BITCAST is killed in Pass 1b.
                if (alive_count > 0u && scalar_only && has_late_subs)
                {
                    uint32_t i = 0u;
                    while (i + 4u <= old_ni && alive_count > 0u)
                    {
                        uint32_t hits = 0u;
                        i = wf_promo_next_late_ptradd_avx512(insts, i, old_ni, late_id, &hits);
                        if (hits == 0u)
                        {
                            break;
                        }
                        while (hits != 0u)
                        {
                            const uint32_t lane = (uint32_t)_tzcnt_u32(hits) >> 2;
                            hits = _blsr_u32(hits);
                            const uint32_t id = i + lane;
                            const WfOptInst in = insts[id];
                            if (in.op1 < old_ni && insts[in.op1].op == WF_IR_OP_ICONST)
                            {
                                const uint64_t off64 = aux[in.op1].imm_u64;
                                const int32_t s = wf_promo_bsearch_late_sub(
                                    ssa_hint->late_sub, ssa_hint->late_sub_count, off64);
                                if (s >= 0 && off64 <= (uint64_t)ssa_hint->late_sub[s] +
                                                           (uint64_t)ssa_hint->late_sub[64u + (uint32_t)s])
                                {
                                    const int32_t aid = (int32_t)sub_to_obj[s];
                                    if (aid >= 0 && objs[aid].alive != 0u)
                                    {
                                        const uint8_t rel = (uint8_t)(off64 - (uint64_t)ssa_hint->late_sub[s]);
                                        if (rel != 0u)
                                        {
                                            wf_promo_kill_obj(objs, &alive_count, aid);
                                        }
                                        else
                                        {
                                            wf_promo_bit_set(ptr_bits, id);
                                            wf_promo_bit_set(special_bits, id);
                                            ptr_obj[id] = (uint16_t)aid;
                                            ptr_off[id] = 0u;
                                            if (id < min_ptr_id)
                                            {
                                                min_ptr_id = id;
                                            }
                                            if (id > max_ptr_id)
                                            {
                                                max_ptr_id = id;
                                            }
                                            derived_ptr_count += 1u;
                                        }
                                    }
                                }
                                else
                                {
                                    for (uint32_t lk = first_late_obj; lk < nobj; lk += 1u)
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, (int32_t)lk);
                                    }
                                }
                            }
                            else
                            {
                                wf_promo_kill_obj(objs, &alive_count, (int32_t)sub_to_obj[0]);
                            }
                        }
                        i += 4u;
                    }
                    for (; i < old_ni && alive_count > 0u; i += 1u)
                    {
                        const WfOptInst in = insts[i];
                        if (in.op == WF_IR_OP_PTRADD && in.op0 == late_id)
                        {
                            if (in.op1 < old_ni && insts[in.op1].op == WF_IR_OP_ICONST)
                            {
                                const uint64_t off64 = aux[in.op1].imm_u64;
                                const int32_t s = wf_promo_bsearch_late_sub(
                                    ssa_hint->late_sub, ssa_hint->late_sub_count, off64);
                                if (s >= 0 && off64 <= (uint64_t)ssa_hint->late_sub[s] +
                                                           (uint64_t)ssa_hint->late_sub[64u + (uint32_t)s])
                                {
                                    const int32_t aid = (int32_t)sub_to_obj[s];
                                    if (aid >= 0 && objs[aid].alive != 0u)
                                    {
                                        const uint8_t rel = (uint8_t)(off64 - (uint64_t)ssa_hint->late_sub[s]);
                                        if (rel != 0u)
                                        {
                                            wf_promo_kill_obj(objs, &alive_count, aid);
                                        }
                                        else
                                        {
                                            wf_promo_bit_set(ptr_bits, i);
                                            wf_promo_bit_set(special_bits, i);
                                            ptr_obj[i] = (uint16_t)aid;
                                            ptr_off[i] = 0u;
                                            if (i < min_ptr_id)
                                            {
                                                min_ptr_id = i;
                                            }
                                            if (i > max_ptr_id)
                                            {
                                                max_ptr_id = i;
                                            }
                                            derived_ptr_count += 1u;
                                        }
                                    }
                                }
                                else
                                {
                                    for (uint32_t lk = first_late_obj; lk < nobj; lk += 1u)
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, (int32_t)lk);
                                    }
                                }
                            }
                            else
                            {
                                wf_promo_kill_obj(objs, &alive_count, (int32_t)sub_to_obj[0]);
                            }
                        }
                    }
                }
                else if (alive_count > 0u && !scalar_only)
                {
                    const __m512i v_op_mask = _mm512_set1_epi32(0xFF);
                    const __m512i v_opty_mask = _mm512_set1_epi32(0xFFFF);
                    const __m512i v_ptradd = _mm512_set1_epi32((int)WF_IR_OP_PTRADD);
                    const __m512i v_pbc = _mm512_set1_epi32((int)WF_IR_OP_BITCAST | ((int)WF_IR_TY_PTR << 8));
                    const __m512i v_old_ni = _mm512_set1_epi32((int)old_ni);
                    const __m512i v_lane_off = _mm512_setr_epi32(0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3);
                    const __m512i v_late_id = _mm512_set1_epi32((int)late_id);
                    const __m512i v_one = _mm512_set1_epi32(1);
                    const __m512i v_7 = _mm512_set1_epi32(7);
                    const __m512i v_31 = _mm512_set1_epi32(31);
                    const __m512i v_zero = _mm512_setzero_si512();
                    __m512i v_min_ptr = _mm512_set1_epi32((int)(min_ptr_id <= max_ptr_id ? min_ptr_id : 0u));
                    __m512i v_span_ptr =
                        _mm512_set1_epi32((int)(min_ptr_id <= max_ptr_id ? (max_ptr_id - min_ptr_id) : 0u));
                    uint32_t ptr_base = min_ptr_id <= max_ptr_id ? (min_ptr_id & ~63u) : 0u;
                    bool fast_ptr_vec = min_ptr_id <= max_ptr_id && (max_ptr_id - ptr_base) < 1024u;
                    __m512i v_ptr_base = _mm512_set1_epi32((int)ptr_base);
                    __m512i v_ptr_lo = fast_ptr_vec
                                           ? _mm512_loadu_si512((const void*)((const uint8_t*)(ptr_bits + (ptr_base >> 6))))
                                           : v_zero;
                    __m512i v_ptr_hi =
                        fast_ptr_vec
                            ? _mm512_loadu_si512((const void*)((const uint8_t*)(ptr_bits + (ptr_base >> 6)) + 64u))
                            : v_zero;
                    bool has_backward_ptr_op = false;
                    bool changed = true;
                    for (uint32_t iter = 0u; iter < 4u && changed && alive_count > 0u; iter += 1u)
                    {
                        changed = false;
                        uint32_t i = 0u;
                        while (i < old_ni && alive_count > 0u)
                        {
                            uint32_t hits = 0u;
                            uint32_t op_m_bits = 0u;
                            uint32_t step = 1u;
                            if (i + 4u <= old_ni)
                            {
                                step = 4u;
                                const __m512i v = _mm512_loadu_si512((const void*)(insts + i));
                                const __mmask16 m_pa = _mm512_mask_cmpeq_epi32_mask(
                                    (__mmask16)0x1111u, _mm512_and_si512(v, v_op_mask), v_ptradd);
                                const __mmask16 m_bc = _mm512_mask_cmpeq_epi32_mask(
                                    (__mmask16)0x1111u, _mm512_and_si512(v, v_opty_mask), v_pbc);
                                const __mmask16 op_m = m_pa | m_bc;
                                if (op_m == 0u)
                                {
                                    i += 4u;
                                    continue;
                                }
                                op_m_bits = (uint32_t)op_m;
                                const __mmask16 op0_m = (__mmask16)(op_m_bits << 1);
                                if (!has_backward_ptr_op)
                                {
                                    const __m512i v_id = _mm512_add_epi32(_mm512_set1_epi32((int)i), v_lane_off);
                                    const __mmask16 lt_ni = _mm512_mask_cmplt_epu32_mask(op0_m, v, v_old_ni);
                                    if (_mm512_mask_cmpgt_epu32_mask(lt_ni, v, v_id) != 0u)
                                    {
                                        has_backward_ptr_op = true;
                                    }
                                }
                                __mmask16 matched = 0u;
                                if (min_ptr_id <= max_ptr_id)
                                {
                                    const __mmask16 in_m = _mm512_mask_cmple_epu32_mask(
                                        op0_m, _mm512_sub_epi32(v, v_min_ptr), v_span_ptr);
                                    if (in_m != 0u)
                                    {
                                        if (fast_ptr_vec)
                                        {
                                            const __m512i rel = _mm512_sub_epi32(v, v_ptr_base);
                                            const __m512i bytes = _mm512_permutex2var_epi8(
                                                v_ptr_lo, _mm512_srli_epi32(rel, 3), v_ptr_hi);
                                            const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
                                            matched = _mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
                                        }
                                        else
                                        {
                                            const __m512i widx = _mm512_srli_epi32(v, 5);
                                            const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(v, v_31));
                                            const __m512i w = _mm512_mask_i32gather_epi32(
                                                v_zero, in_m, widx, (const void*)ptr_bits, 4);
                                            matched = _mm512_mask_test_epi32_mask(in_m, w, bmsk);
                                        }
                                    }
                                }
                                if (has_late_subs)
                                {
                                    matched |=
                                        _mm512_mask_cmpeq_epi32_mask((__mmask16)((uint32_t)m_pa << 1), v, v_late_id);
                                }
                                hits = (uint32_t)matched;
                                if (hits == 0u)
                                {
                                    i += 4u;
                                    continue;
                                }
                            }
                            else if (insts[i].op == WF_IR_OP_PTRADD ||
                                     (insts[i].op == WF_IR_OP_BITCAST && insts[i].ty == WF_IR_TY_PTR))
                            {
                                if (insts[i].op0 > i && insts[i].op0 < old_ni)
                                {
                                    has_backward_ptr_op = true;
                                }
                                hits = 1u;
                            }
                            while (hits != 0u)
                            {
                                const uint32_t lane = (uint32_t)_tzcnt_u32(hits) >> 2;
                                hits = _blsr_u32(hits);
                                const uint32_t id = i + lane;
                                const WfOptInst in = insts[id];
                                bool added_ptr = false;
                                if (has_late_subs && in.op == WF_IR_OP_PTRADD && in.op0 == late_id)
                                {
                                    if (in.op1 < old_ni && insts[in.op1].op == WF_IR_OP_ICONST)
                                    {
                                        const uint64_t off64 = aux[in.op1].imm_u64;
                                        const int32_t s = wf_promo_bsearch_late_sub(
                                            ssa_hint->late_sub, ssa_hint->late_sub_count, off64);
                                        if (s >= 0 && off64 <= (uint64_t)ssa_hint->late_sub[s] +
                                                                   (uint64_t)ssa_hint->late_sub[64u + (uint32_t)s])
                                        {
                                            const int32_t aid = (int32_t)sub_to_obj[s];
                                            if (aid >= 0 && objs[aid].alive != 0u)
                                            {
                                                const uint8_t rel = (uint8_t)(off64 - (uint64_t)ssa_hint->late_sub[s]);
                                                if (scalar_only && rel != 0u)
                                                {
                                                    wf_promo_kill_obj(objs, &alive_count, aid);
                                                }
                                                else if (!wf_promo_bit_get(ptr_bits, id) ||
                                                         ptr_obj[id] != (uint16_t)aid || ptr_off[id] != rel)
                                                {
                                                    wf_promo_bit_set(ptr_bits, id);
                                                    wf_promo_bit_set(special_bits, id);
                                                    ptr_obj[id] = (uint16_t)aid;
                                                    ptr_off[id] = rel;
                                                    added_ptr = true;
                                                }
                                            }
                                        }
                                        else
                                        {
                                            for (uint32_t lk = first_late_obj; lk < nobj; lk += 1u)
                                            {
                                                wf_promo_kill_obj(objs, &alive_count, (int32_t)lk);
                                            }
                                        }
                                    }
                                    else
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, (int32_t)sub_to_obj[0]);
                                    }
                                }
                                else if (min_ptr_id <= max_ptr_id && in.op0 <= max_ptr_id &&
                                         wf_promo_bit_get(ptr_bits, in.op0))
                                {
                                    const int32_t aid = (int32_t)ptr_obj[in.op0];
                                    if (objs[aid].alive != 0u)
                                    {
                                        if (scalar_only)
                                        {
                                            wf_promo_kill_obj(objs, &alive_count, aid);
                                        }
                                        else if (in.op == WF_IR_OP_PTRADD)
                                        {
                                            if (in.op1 < old_ni && insts[in.op1].op == WF_IR_OP_ICONST)
                                            {
                                                const int64_t noff =
                                                    (int64_t)ptr_off[in.op0] + (int64_t)aux[in.op1].imm_u64;
                                                if (noff >= 0 && noff <= (int64_t)objs[aid].size)
                                                {
                                                    if (!wf_promo_bit_get(ptr_bits, id) ||
                                                        ptr_obj[id] != (uint16_t)aid ||
                                                        ptr_off[id] != (uint8_t)noff)
                                                    {
                                                        wf_promo_bit_set(ptr_bits, id);
                                                        wf_promo_bit_set(special_bits, id);
                                                        ptr_obj[id] = (uint16_t)aid;
                                                        ptr_off[id] = (uint8_t)noff;
                                                        added_ptr = true;
                                                    }
                                                }
                                                else
                                                {
                                                    wf_promo_kill_obj(objs, &alive_count, aid);
                                                }
                                            }
                                            else
                                            {
                                                wf_promo_kill_obj(objs, &alive_count, aid);
                                            }
                                        }
                                        else if (!wf_promo_bit_get(ptr_bits, id) || ptr_obj[id] != (uint16_t)aid ||
                                                 ptr_off[id] != ptr_off[in.op0])
                                        {
                                            wf_promo_bit_set(ptr_bits, id);
                                            wf_promo_bit_set(special_bits, id);
                                            ptr_obj[id] = (uint16_t)aid;
                                            ptr_off[id] = ptr_off[in.op0];
                                            added_ptr = true;
                                        }
                                    }
                                }
                                if (added_ptr)
                                {
                                    if (id < min_ptr_id)
                                    {
                                        min_ptr_id = id;
                                    }
                                    if (id > max_ptr_id)
                                    {
                                        max_ptr_id = id;
                                    }
                                    v_min_ptr = _mm512_set1_epi32((int)min_ptr_id);
                                    v_span_ptr = _mm512_set1_epi32((int)(max_ptr_id - min_ptr_id));
                                    ptr_base = min_ptr_id & ~63u;
                                    fast_ptr_vec = (max_ptr_id - ptr_base) < 1024u;
                                    if (fast_ptr_vec)
                                    {
                                        const uint8_t* const pb = (const uint8_t*)(ptr_bits + (ptr_base >> 6));
                                        v_ptr_base = _mm512_set1_epi32((int)ptr_base);
                                        v_ptr_lo = _mm512_loadu_si512((const void*)pb);
                                        v_ptr_hi = _mm512_loadu_si512((const void*)(pb + 64u));
                                    }
                                    derived_ptr_count += 1u;
                                    changed = true;
                                    if (lane < 3u && step == 4u && (op_m_bits >> ((lane + 1u) * 4u)) != 0u)
                                    {
                                        step = lane + 1u;
                                        hits = 0u;
                                    }
                                }
                            }
                            i += step;
                        }
                        if (!has_backward_ptr_op)
                        {
                            changed = false;
                            break;
                        }
                    }
                    if (changed && alive_count > 0u)
                    {
                        for (uint32_t aid = 0u; aid < nobj; aid += 1u)
                        {
                            objs[aid].alive = 0u;
                        }
                        alive_count = 0u;
                    }
                }
                // Kill any object whose derived pointer escapes through call_args, phi_args, or home_writes.
                if (derived_ptr_count > 0u && alive_count > 0u && min_ptr_id <= max_ptr_id)
                {
                    const uint32_t span = max_ptr_id - min_ptr_id;
                    if (fn->call_arg_count != 0u)
                    {
                        wf_promo_kill_ptrs_u32(fn->call_args, fn->call_arg_count, ptr_bits, ptr_obj, objs,
                                               &alive_count, min_ptr_id, span);
                    }
                    if (alive_count != 0u && fn->phi_arg_count != 0u)
                    {
                        wf_promo_kill_ptrs_u32(fn->phi_args, fn->phi_arg_count, ptr_bits, ptr_obj, objs,
                                               &alive_count, min_ptr_id, span);
                    }
                    if (alive_count != 0u && fn->home_write_count != 0u)
                    {
                        wf_promo_kill_ptrs_hw(fn->home_writes, fn->home_write_count, ptr_bits, ptr_obj, objs,
                                              &alive_count, min_ptr_id, span);
                    }
                }
            }

            // Lazy unpack_ok initialization: runs ONLY when bb0 has an agg PARAM or function emitted an agg-returning CALL.
            uint8_t* unpack_ok = NULL;
            uint32_t unpack_cand_count = 0u;
            uint32_t unpacked_hit = 0u;
            uint32_t min_hot_id = UINT32_MAX;
            uint32_t max_hot_id = 0u;
            if (alive_count > 0u && min_ptr_id <= max_ptr_id)
            {
                memcpy(hot_bits, ptr_bits, (size_t)bit_words * sizeof(uint64_t));
                min_hot_id = min_ptr_id;
                max_hot_id = max_ptr_id;
            }
            if (has_agg_param)
            {
                const uint32_t p_lim = fn->param_count <= 64u && fn->param_count <= old_ni ? fn->param_count : 0u;
                for (uint32_t p = 0u; p < p_lim && ok; p += 1u)
                {
                    if (insts[p].op == WF_IR_OP_PARAM && insts[p].ty == WF_IR_TY_AGG)
                    {
                        const uint8_t cls = (uint8_t)(aux[p].meta >> BUSTER_WF_IR_ABI_SHIFT);
                        const uint32_t asz = wf_ir_aux_hi(aux[p].imm_u64);
                        if ((wf_ir_abi_part(cls, 0u) != 0u || wf_ir_abi_part(cls, 1u) != 0u) && cls != WF_IR_ABI_X87 &&
                            asz >= 1u && asz <= BUSTER_WF_PROMO_MAX_OBJ_BYTES)
                        {
                            if (unpack_ok == NULL)
                            {
                                unpack_ok = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)old_ni, 64u);
                                ok = unpack_ok != NULL;
                                scratch_ok = scratch_ok && ok;
                            }
                            if (ok)
                            {
                                unpack_ok[p] = 1u;
                                wf_promo_bit_set(hot_bits, p);
                                if (p < min_hot_id)
                                {
                                    min_hot_id = p;
                                }
                                if (p > max_hot_id)
                                {
                                    max_hot_id = p;
                                }
                                unpack_cand_count += 1u;
                            }
                        }
                    }
                }
            }
            const bool may_have_agg_call_ret =
                !scalar_only && fn->const_pool_count != 0u &&
                (ssa_hint == NULL || (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_AGG_CALL_RET) != 0u);
            if (ok && alive_count > 0u)
            {
                uint32_t sum_obj_bytes = 0u;
                for (uint32_t aid = 0u; aid < nobj; aid += 1u)
                {
                    if (objs[aid].alive != 0u)
                    {
                        objs[aid].ty_off = sum_obj_bytes;
                        sum_obj_bytes += (uint32_t)objs[aid].size;
                    }
                }
                if (sum_obj_bytes > 0u)
                {
                    ty_masks =
                        (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)sum_obj_bytes * sizeof(uint32_t), 64u);
                    ok = ty_masks != NULL;
                    scratch_ok = scratch_ok && ok;
                }
            }

            if (ok && (alive_count > 0u || unpack_cand_count > 0u || may_have_agg_call_ret))
            {
                _Static_assert(WF_IR_OP_CALL + 1u == WF_IR_OP_CALL_IND && WF_IR_OP_CALL + 2u == WF_IR_OP_SYSCALL,
                               "CALL/CALL_IND/CALL_HELPER must be adjacent for 1-instruction AVX-512 match");
                // Lazily allocated aggregate-load metadata (dense WfPromoAggSlot) and stack-first copy edge buffer.
                uint64_t* agg_src_bits = NULL;
                uint16_t* agg_src_idx = NULL;
                WfPromoAggSlot stack_agg_slots[64];
                WfPromoAggSlot* agg_slots = stack_agg_slots;
                uint32_t agg_slot_cap = 64u;
                uint32_t agg_slot_count = 0u;
                const uint32_t max_agg_slots = old_ni < 65535u ? old_ni : 65535u;
                WfPromoCopyEdge stack_edges[32];
                WfPromoCopyEdge* edges = stack_edges;
                uint32_t edge_cap = 32u;
                uint32_t edge_count = 0u;
                const uint32_t max_edges = old_ni + 16u;
                uint32_t agg_use_count = 0u;
                uint32_t first_agg_src_id = UINT32_MAX;
                uint32_t agg_call_seen = 0u;
                bool has_agg_or_unpack = unpack_cand_count > 0u;
                bool need_vec_check = false;
                bool any_nz_memset = false;

                // Pass 1b: Outlined zero-spill AVX-512 scan with deferred op_rm LUT and 1024-bit exact/bloom test.
                uint64_t hot_bloom[16];
                bool fast_hot_vec = true;
                if (min_hot_id <= max_hot_id)
                {
                    __m512i tmp_base = _mm512_setzero_si512();
                    __m512i tmp_lo = _mm512_setzero_si512();
                    __m512i tmp_hi = _mm512_setzero_si512();
                    fast_hot_vec = wf_promo_load_vec1024(hot_bits, min_hot_id, max_hot_id, hot_bloom, &tmp_base,
                                                         &tmp_lo, &tmp_hi);
                }
                uint32_t i = 0u;
                while (i < old_ni && ok && (alive_count > 0u || unpack_cand_count > 0u || may_have_agg_call_ret))
                {
                    uint32_t hit_mask = 0u;
                    uint32_t step = 1u;
                    bool exact_hit = false;
                    if (i + 4u <= old_ni)
                    {
                        const uint8_t call_mode = agg_src_bits != NULL ? 2u : (may_have_agg_call_ret ? 1u : 0u);
                        i = wf_promo_pass1b_next_hit_avx512(insts, i, old_ni, hot_bits, hot_bloom, min_hot_id,
                                                            max_hot_id, fast_hot_vec, call_mode, &hit_mask);
                        if (hit_mask == 0u)
                        {
                            continue;
                        }
                        step = 4u;
                        exact_hit = true;
                    }
                    else
                    {
                        hit_mask = 1u;
                    }
                    while (hit_mask != 0u && ok)
                    {
                        const uint32_t lane = (uint32_t)_tzcnt_u32(hit_mask) >> 2;
                        hit_mask &= ~(UINT32_C(0xF) << (lane * 4u));
                        const uint32_t id = i + lane;
                        const WfOptInst in = insts[id];
                        const uint8_t op = in.op;
                        if (BUSTER_UNLIKELY(!exact_hit))
                        {
                            const uint32_t s0 = min_hot_id <= max_hot_id && in.op0 <= max_hot_id ? in.op0 : sentinel_bit;
                            const uint32_t s1 = min_hot_id <= max_hot_id && in.op1 <= max_hot_id ? in.op1 : sentinel_bit;
                            const uint32_t s2 = min_hot_id <= max_hot_id && in.op2 <= max_hot_id ? in.op2 : sentinel_bit;
                            const uint64_t op_hit =
                                ((hot_bits[s0 >> 6] >> (s0 & 63u)) | (hot_bits[s1 >> 6] >> (s1 & 63u)) |
                                 (hot_bits[s2 >> 6] >> (s2 & 63u))) &
                                UINT64_C(1);
                            const bool call_hit =
                                (agg_src_bits != NULL &&
                                 (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL)) ||
                                (may_have_agg_call_ret && (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND) &&
                                 in.ty == WF_IR_TY_AGG);
                            if (op_hit == 0u && !call_hit)
                            {
                                continue;
                            }
                        }
                        switch (op)
                        {
                            case WF_IR_OP_PHI:
                                break;
                            case WF_IR_OP_PTRADD:
                                if (scalar_only && !(has_late_subs && in.op0 == late_id))
                                {
                                    wf_promo_kill_obj(objs, &alive_count,
                                                      wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0));
                                }
                                wf_promo_kill_obj(objs, &alive_count,
                                                  wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op1));
                                break;
                            case WF_IR_OP_PHI2:
                            {
                                const uint32_t vs[2] = { in.op0, in.op1 };
                                for (uint32_t k = 0u; k < 2u; k += 1u)
                                {
                                    wf_promo_kill_obj(objs, &alive_count,
                                                      wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, vs[k]));
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, vs[k]);
                                    wf_promo_kill_obj(
                                        objs, &alive_count,
                                        wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, vs[k]));
                                }
                                break;
                            }
                            case WF_IR_OP_CALL:
                            case WF_IR_OP_CALL_IND:
                            case WF_IR_OP_SYSCALL:
                            {
                                if (op == WF_IR_OP_CALL_IND)
                                {
                                    wf_promo_kill_obj(objs, &alive_count,
                                                      wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0));
                                }
                                if (agg_src_bits != NULL && min_hot_id <= max_hot_id)
                                {
                                    const uint32_t off = wf_ir_aux_lo(aux[id].imm_u64);
                                    const uint32_t cnt = wf_ir_aux_hi(aux[id].imm_u64);
                                    for (uint32_t k = 0u; k < cnt && off + k < fn->call_arg_count; k += 1u)
                                    {
                                        const uint32_t v = fn->call_args[off + k];
                                        if (v <= max_hot_id)
                                        {
                                            const int32_t slot =
                                                wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, v);
                                            if (slot >= 0)
                                            {
                                                agg_call_seen += 1u;
                                                const WfPromoAggSlot as = agg_slots[slot];
                                                const int32_t aid = (int32_t)as.obj;
                                                if (objs[aid].alive != 0u)
                                                {
                                                    const uint32_t asz = as.sz;
                                                    const uint32_t aoff = as.off;
                                                    const uint8_t cls = wf_promo_call_arg_abi(fn, id, k);
                                                    const bool vec_big = (cls == WF_IR_ABI_VEC32 && asz == 32u) ||
                                                                         (cls == WF_IR_ABI_VEC64 && asz == 64u);
                                                    if (op == WF_IR_OP_SYSCALL || cls == WF_IR_ABI_X87 ||
                                                        cls == WF_IR_ABI_EMPTY || (asz > 16u && !vec_big) || v > id)
                                                    {
                                                        wf_promo_kill_obj(objs, &alive_count, aid);
                                                    }
                                                    else
                                                    {
                                                        wf_promo_bit_set(special_bits, id);
                                                        agg_use_count += 1u;
                                                        if (asz > 8u && wf_ir_abi_part(cls, 0u) != 3u)
                                                        {
                                                            objs[aid].split_pts |= UINT64_C(1) << (aoff + 8u);
                                                        }
                                                        if (wf_ir_abi_part(cls, 0u) == 3u)
                                                        {
                                                            need_vec_check = true;
                                                        }
                                                        wf_promo_note_abi_hints(&objs[aid], aoff, asz, cls);
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                                if (may_have_agg_call_ret && op != WF_IR_OP_SYSCALL && in.ty == WF_IR_TY_AGG)
                                {
                                    const uint8_t cls = wf_promo_call_ret_abi(fn, id);
                                    const uint32_t at = aux[id].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
                                    const uint32_t asz = at != 0u && at - 1u < fn->const_pool_count
                                                             ? (uint32_t)fn->const_pool[at - 1u].lo
                                                             : 0u;
                                    if ((wf_ir_abi_part(cls, 0u) != 0u || wf_ir_abi_part(cls, 1u) != 0u) &&
                                        cls != WF_IR_ABI_X87 && asz >= 1u && asz <= BUSTER_WF_PROMO_MAX_OBJ_BYTES)
                                    {
                                        if (unpack_ok == NULL)
                                        {
                                            unpack_ok = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)old_ni, 64u);
                                            ok = unpack_ok != NULL;
                                            scratch_ok = scratch_ok && ok;
                                        }
                                        if (ok)
                                        {
                                            unpack_ok[id] = 1u;
                                            wf_promo_bit_set(hot_bits, id);
                                            wf_promo_bit_set(special_bits, id);
                                            if (id < min_hot_id)
                                            {
                                                min_hot_id = id;
                                            }
                                            if (id > max_hot_id)
                                            {
                                                max_hot_id = id;
                                            }
                                            if (fast_hot_vec)
                                            {
                                                __m512i tb = _mm512_setzero_si512();
                                                __m512i tl = _mm512_setzero_si512();
                                                __m512i th = _mm512_setzero_si512();
                                                fast_hot_vec = wf_promo_load_vec1024(hot_bits, min_hot_id, max_hot_id,
                                                                                     hot_bloom, &tb, &tl, &th);
                                            }
                                            else
                                            {
                                                wf_promo_bit_set(hot_bloom, id & 1023u);
                                            }
                                            unpack_cand_count += 1u;
                                            has_agg_or_unpack = true;
                                            if (lane < 3u && step == 4u)
                                            {
                                                step = lane + 1u;
                                                hit_mask = 0u;
                                            }
                                        }
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_RET:
                            {
                                wf_promo_kill_obj(objs, &alive_count,
                                                  wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0));
                                wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, in.op0);
                                const int32_t slot = wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, in.op0);
                                if (slot >= 0)
                                {
                                    const WfPromoAggSlot as = agg_slots[slot];
                                    const int32_t aid = (int32_t)as.obj;
                                    if (objs[aid].alive != 0u)
                                    {
                                        const uint32_t asz = as.sz;
                                        const uint32_t aoff = as.off;
                                        const uint8_t cls = (uint8_t)(aux[id].meta >> BUSTER_WF_IR_ABI_SHIFT);
                                        const bool vec_big = (cls == WF_IR_ABI_VEC32 && asz == 32u) ||
                                                             (cls == WF_IR_ABI_VEC64 && asz == 64u);
                                        if (cls == WF_IR_ABI_X87 || cls == WF_IR_ABI_EMPTY || wf_ir_abi_in_memory(cls) ||
                                            (asz > 16u && !vec_big) || in.op0 > id)
                                        {
                                            wf_promo_kill_obj(objs, &alive_count, aid);
                                        }
                                        else
                                        {
                                            wf_promo_bit_set(special_bits, id);
                                            agg_use_count += 1u;
                                            if (asz > 8u && wf_ir_abi_part(cls, 0u) != 3u)
                                            {
                                                objs[aid].split_pts |= UINT64_C(1) << (aoff + 8u);
                                            }
                                            if (wf_ir_abi_part(cls, 0u) == 3u)
                                            {
                                                need_vec_check = true;
                                            }
                                            wf_promo_note_abi_hints(&objs[aid], aoff, asz, cls);
                                        }
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_LOAD:
                            {
                                const int32_t aid = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                if (aid >= 0 && objs[aid].alive != 0u)
                                {
                                    const uint32_t off = ptr_off[in.op0];
                                    const uint32_t sz = wf_ir_type_bytes(in.ty);
                                    if ((in.flags & BUSTER_WF_IR_F_VOLATILE) != 0u || wf_ir_type_is_mask(in.ty) ||
                                        sz == 0u || off + sz > (uint32_t)objs[aid].size ||
                                        (scalar_only && (off != 0u || sz != (uint32_t)objs[aid].size)))
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, aid);
                                    }
                                    else
                                    {
                                        wf_promo_bit_set(special_bits, id);
                                        objs[aid].split_pts |= UINT64_C(1) << off;
                                        if (off + sz < (uint32_t)objs[aid].size)
                                        {
                                            objs[aid].split_pts |= UINT64_C(1) << (off + sz);
                                        }
                                        objs[aid].scalar_bytes |= wf_promo_range_mask(off, sz);
                                        ty_masks[objs[aid].ty_off + off] |= UINT32_C(1) << in.ty;
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_STORE:
                            {
                                wf_promo_kill_obj(objs, &alive_count,
                                                  wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op1));
                                const int32_t aid = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                if (aid >= 0 && objs[aid].alive != 0u)
                                {
                                    const uint32_t off = ptr_off[in.op0];
                                    const uint8_t vty = wf_promo_val_ty(fn, in.op1);
                                    const uint32_t sz = wf_ir_type_bytes(vty);
                                    if ((in.flags & BUSTER_WF_IR_F_VOLATILE) != 0u || wf_ir_type_is_mask(vty) ||
                                        sz == 0u || off + sz > (uint32_t)objs[aid].size ||
                                        (scalar_only && (off != 0u || sz != (uint32_t)objs[aid].size)))
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, aid);
                                    }
                                    else
                                    {
                                        wf_promo_bit_set(special_bits, id);
                                        objs[aid].split_pts |= UINT64_C(1) << off;
                                        if (off + sz < (uint32_t)objs[aid].size)
                                        {
                                            objs[aid].split_pts |= UINT64_C(1) << (off + sz);
                                        }
                                        objs[aid].scalar_bytes |= wf_promo_range_mask(off, sz);
                                        ty_masks[objs[aid].ty_off + off] |= UINT32_C(1) << vty;
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_AGG_LOAD:
                            {
                                const int32_t aid = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                if (aid >= 0 && objs[aid].alive != 0u)
                                {
                                    const uint32_t off = ptr_off[in.op0];
                                    const uint32_t sz = wf_ir_aux_lo(aux[id].imm_u64);
                                    if (scalar_only || (in.flags & BUSTER_WF_IR_F_VOLATILE) != 0u || sz == 0u ||
                                        off + sz > (uint32_t)objs[aid].size || agg_slot_count >= max_agg_slots)
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, aid);
                                    }
                                    else
                                    {
                                        if (agg_src_bits == NULL)
                                        {
                                            first_agg_src_id = id;
                                            agg_src_bits = (uint64_t*)wf_opt_ir_arena_zalloc(
                                                scratch, (size_t)bit_words * sizeof(uint64_t), 64u);
                                            agg_src_idx = (uint16_t*)wf_opt_ir_arena_alloc(
                                                scratch, (size_t)old_ni * sizeof(uint16_t), 64u);
                                            ok = agg_src_bits != NULL && agg_src_idx != NULL;
                                            scratch_ok = scratch_ok && ok;
                                        }
                                        if (ok && agg_slot_count == agg_slot_cap)
                                        {
                                            uint32_t ncap = agg_slot_cap * 4u;
                                            if (ncap > max_agg_slots)
                                            {
                                                ncap = max_agg_slots;
                                            }
                                            WfPromoAggSlot* const ns = (WfPromoAggSlot*)wf_opt_ir_arena_alloc(
                                                scratch, (size_t)ncap * sizeof(WfPromoAggSlot), 64u);
                                            if (ns != NULL)
                                            {
                                                memcpy(ns, agg_slots,
                                                       (size_t)agg_slot_count * sizeof(WfPromoAggSlot));
                                                agg_slots = ns;
                                                agg_slot_cap = ncap;
                                            }
                                            else
                                            {
                                                ok = false;
                                                scratch_ok = false;
                                            }
                                        }
                                        if (ok)
                                        {
                                            objs[aid].split_pts |= UINT64_C(1) << off;
                                            if (off + sz < (uint32_t)objs[aid].size)
                                            {
                                                objs[aid].split_pts |= UINT64_C(1) << (off + sz);
                                            }
                                            const uint32_t slot = agg_slot_count++;
                                            agg_slots[slot] = (WfPromoAggSlot){
                                                .obj = (uint16_t)aid,
                                                .off = (uint8_t)off,
                                                .sz = (uint8_t)sz,
                                                .snap_off = 0u,
                                            };
                                            wf_promo_bit_set(agg_src_bits, id);
                                            agg_src_idx[id] = (uint16_t)slot;
                                            wf_promo_bit_set(hot_bits, id);
                                            wf_promo_bit_set(special_bits, id);
                                            if (id < min_hot_id)
                                            {
                                                min_hot_id = id;
                                            }
                                            if (id > max_hot_id)
                                            {
                                                max_hot_id = id;
                                            }
                                            if (fast_hot_vec)
                                            {
                                                __m512i tb = _mm512_setzero_si512();
                                                __m512i tl = _mm512_setzero_si512();
                                                __m512i th = _mm512_setzero_si512();
                                                fast_hot_vec = wf_promo_load_vec1024(hot_bits, min_hot_id, max_hot_id,
                                                                                     hot_bloom, &tb, &tl, &th);
                                            }
                                            else
                                            {
                                                wf_promo_bit_set(hot_bloom, id & 1023u);
                                            }
                                            has_agg_or_unpack = true;
                                            if (lane < 3u && step == 4u)
                                            {
                                                // Re-evaluate remaining lanes in this 4-inst ZMM with newly set hot_bits[id].
                                                step = lane + 1u;
                                                hit_mask = 0u;
                                            }
                                        }
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_AGG_STORE:
                            {
                                const uint32_t sz = wf_ir_aux_lo(aux[id].imm_u64);
                                const int32_t raw_dst = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                const int32_t dst_aid = (raw_dst >= 0 && objs[raw_dst].alive != 0u) ? raw_dst : -1;
                                const int32_t src_slot = wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, in.op1);
                                const int32_t src_aid = src_slot >= 0 ? (int32_t)agg_slots[src_slot].obj : -1;
                                if (dst_aid >= 0)
                                {
                                    const uint32_t off = ptr_off[in.op0];
                                    if (scalar_only || (in.flags & BUSTER_WF_IR_F_VOLATILE) != 0u || sz == 0u ||
                                        off + sz > (uint32_t)objs[dst_aid].size)
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, dst_aid);
                                        if ((in.flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
                                        {
                                            wf_promo_kill_obj(objs, &alive_count, src_aid);
                                        }
                                        wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni,
                                                              in.op1);
                                    }
                                    else
                                    {
                                        wf_promo_bit_set(special_bits, id);
                                        objs[dst_aid].split_pts |= UINT64_C(1) << off;
                                        if (off + sz < (uint32_t)objs[dst_aid].size)
                                        {
                                            objs[dst_aid].split_pts |= UINT64_C(1) << (off + sz);
                                        }
                                        if (src_aid >= 0)
                                        {
                                            if (in.op1 > id)
                                            {
                                                wf_promo_kill_obj(objs, &alive_count, src_aid);
                                                wf_promo_kill_obj(objs, &alive_count, dst_aid);
                                            }
                                            else
                                            {
                                                if (edge_count == edge_cap && edge_cap < max_edges)
                                                {
                                                    WfPromoCopyEdge* const ne = (WfPromoCopyEdge*)wf_opt_ir_arena_alloc(
                                                        scratch, (size_t)max_edges * sizeof(WfPromoCopyEdge), 64u);
                                                    if (ne != NULL)
                                                    {
                                                        memcpy(ne, edges, (size_t)edge_count * sizeof(WfPromoCopyEdge));
                                                        edges = ne;
                                                        edge_cap = max_edges;
                                                    }
                                                    else
                                                    {
                                                        ok = false;
                                                        scratch_ok = false;
                                                    }
                                                }
                                                if (ok && edge_count < edge_cap)
                                                {
                                                    edges[edge_count++] = (WfPromoCopyEdge){
                                                        .src_obj = (uint16_t)src_aid,
                                                        .dst_obj = (uint16_t)dst_aid,
                                                        .src_off = agg_slots[src_slot].off,
                                                        .dst_off = (uint8_t)off,
                                                        .len = (uint8_t)sz,
                                                    };
                                                }
                                                else if (ok)
                                                {
                                                    wf_promo_kill_obj(objs, &alive_count, dst_aid);
                                                }
                                            }
                                        }
                                        else if (in.op1 < old_ni)
                                        {
                                            const WfOptInst src_in = insts[in.op1];
                                            uint32_t src_sz = UINT32_MAX;
                                            if (src_in.op == WF_IR_OP_PARAM)
                                            {
                                                src_sz = wf_ir_aux_hi(aux[in.op1].imm_u64);
                                            }
                                            else if (src_in.op == WF_IR_OP_CALL || src_in.op == WF_IR_OP_CALL_IND)
                                            {
                                                const uint32_t at = aux[in.op1].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
                                                src_sz = at != 0u && at - 1u < fn->const_pool_count
                                                             ? (uint32_t)fn->const_pool[at - 1u].lo
                                                             : 0u;
                                            }
                                            else if (src_in.op == WF_IR_OP_AGG_LOAD || src_in.op == WF_IR_OP_VA_ARG)
                                            {
                                                src_sz = wf_ir_aux_lo(aux[in.op1].imm_u64);
                                            }
                                            if (src_sz < sz)
                                            {
                                                wf_promo_kill_obj(objs, &alive_count, dst_aid);
                                                wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit,
                                                                      old_ni, in.op1);
                                            }
                                            else if (src_in.op == WF_IR_OP_PARAM || src_in.op == WF_IR_OP_CALL ||
                                                     src_in.op == WF_IR_OP_CALL_IND)
                                            {
                                                const uint8_t cls =
                                                    src_in.op == WF_IR_OP_PARAM
                                                        ? (uint8_t)(aux[in.op1].meta >> BUSTER_WF_IR_ABI_SHIFT)
                                                        : wf_promo_call_ret_abi(fn, in.op1);
                                                if (in.op1 > id)
                                                {
                                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit,
                                                                          old_ni, in.op1);
                                                }
                                                else if (unpack_ok != NULL && unpack_ok[in.op1] != 0u)
                                                {
                                                    wf_promo_mark_unpack_hit(unpack_ok, &unpacked_hit, in.op1);
                                                    if (sz > 8u && wf_ir_abi_part(cls, 0u) != 3u)
                                                    {
                                                        objs[dst_aid].split_pts |= UINT64_C(1) << (off + 8u);
                                                    }
                                                    wf_promo_note_abi_hints(&objs[dst_aid], off, sz, cls);
                                                }
                                            }
                                            else if (src_in.op == WF_IR_OP_AGG_MAKE || src_in.op == WF_IR_OP_AGG_MAKE2)
                                            {
                                                if ((src_in.op == WF_IR_OP_AGG_MAKE2 ||
                                                     wf_ir_aux_hi(aux[in.op1].imm_u64) == 8u) &&
                                                    off + 8u < (uint32_t)objs[dst_aid].size)
                                                {
                                                    objs[dst_aid].split_pts |= UINT64_C(1) << (off + 8u);
                                                }
                                                else if (off == 0u)
                                                {
                                                    const uint32_t b0 = wf_ir_type_bytes(wf_promo_val_ty(fn, src_in.op0));
                                                    objs[dst_aid].abi_hints |=
                                                        b0 == 16u ? 4u : b0 == 32u ? 8u : b0 == 64u ? 16u : 0u;
                                                    if (src_in.op == WF_IR_OP_AGG_MAKE && b0 > 8u)
                                                    {
                                                        need_vec_check = true;
                                                    }
                                                }
                                                else if (src_in.op == WF_IR_OP_AGG_MAKE &&
                                                         wf_ir_type_bytes(wf_promo_val_ty(fn, src_in.op0)) > 8u)
                                                {
                                                    need_vec_check = true;
                                                }
                                                if (in.op1 > id)
                                                {
                                                    wf_promo_kill_obj(objs, &alive_count, dst_aid);
                                                }
                                            }
                                        }
                                    }
                                }
                                else if (in.op1 < old_ni)
                                {
                                    if (unpack_ok != NULL && unpack_ok[in.op1] != 0u)
                                    {
                                        if (in.op1 < id && wf_promo_ext_agg_store_ok(fn, id, in.op1, sz))
                                        {
                                            wf_promo_mark_unpack_hit(unpack_ok, &unpacked_hit, in.op1);
                                            wf_promo_bit_set(special_bits, id);
                                            agg_use_count += 1u;
                                        }
                                        else
                                        {
                                            wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni,
                                                                  in.op1);
                                        }
                                    }
                                    if (src_aid >= 0)
                                    {
                                        if ((in.flags & BUSTER_WF_IR_F_VOLATILE) != 0u || in.op1 > id)
                                        {
                                            wf_promo_kill_obj(objs, &alive_count, src_aid);
                                        }
                                        else
                                        {
                                            wf_promo_bit_set(special_bits, id);
                                            agg_use_count += 1u;
                                        }
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_AGG_GET:
                            {
                                if (in.op0 < old_ni)
                                {
                                    const int32_t slot = wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, in.op0);
                                    if (slot >= 0)
                                    {
                                        const WfPromoAggSlot as = agg_slots[slot];
                                        const int32_t aid = (int32_t)as.obj;
                                        if (objs[aid].alive != 0u)
                                        {
                                            const uint32_t goff = wf_ir_aux_lo(aux[id].imm_u64);
                                            const uint32_t nb = wf_ir_type_bytes(in.ty);
                                            const uint32_t aoff = as.off;
                                            const uint32_t asz = as.sz;
                                            if (in.op0 > id || goff >= asz)
                                            {
                                                wf_promo_kill_obj(objs, &alive_count, aid);
                                            }
                                            else
                                            {
                                                wf_promo_bit_set(special_bits, id);
                                                agg_use_count += 1u;
                                                const uint32_t end = goff + nb <= asz ? goff + nb : asz;
                                                objs[aid].split_pts |= UINT64_C(1) << (aoff + goff);
                                                if (aoff + end < (uint32_t)objs[aid].size)
                                                {
                                                    objs[aid].split_pts |= UINT64_C(1) << (aoff + end);
                                                }
                                                if (nb > 8u)
                                                {
                                                    need_vec_check = true;
                                                }
                                            }
                                        }
                                    }
                                    else if (unpack_ok != NULL && unpack_ok[in.op0] != 0u)
                                    {
                                        const WfOptInst sin = insts[in.op0];
                                        const uint32_t goff = wf_ir_aux_lo(aux[id].imm_u64);
                                        const uint32_t nb = wf_ir_type_bytes(in.ty);
                                        const uint8_t scls = sin.op == WF_IR_OP_PARAM
                                                                 ? (uint8_t)(aux[in.op0].meta >> BUSTER_WF_IR_ABI_SHIFT)
                                                                 : wf_promo_call_ret_abi(fn, in.op0);
                                        const uint32_t ssz =
                                            sin.op == WF_IR_OP_PARAM
                                                ? wf_ir_aux_hi(aux[in.op0].imm_u64)
                                                : (uint32_t)fn->const_pool[(aux[in.op0].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT) - 1u].lo;
                                        const uint32_t pbytes = (goff == 0u || goff == 8u)
                                                                    ? wf_ir_type_bytes(wf_promo_abi_part_ty(scls, goff >> 3, ssz))
                                                                    : 0u;
                                        if (in.op0 > id || (goff != 0u && goff != 8u) || pbytes == 0u || nb > pbytes ||
                                            (nb > 8u && nb != pbytes))
                                        {
                                            wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni,
                                                                  in.op0);
                                        }
                                        else
                                        {
                                            wf_promo_bit_set(special_bits, id);
                                            agg_use_count += 1u;
                                        }
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_MEMCPY:
                            case WF_IR_OP_MEMMOVE:
                            {
                                const int32_t raw_d = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                const int32_t raw_s = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op1);
                                const int32_t dst_aid = (raw_d >= 0 && objs[raw_d].alive != 0u) ? raw_d : -1;
                                const int32_t src_aid = (raw_s >= 0 && objs[raw_s].alive != 0u) ? raw_s : -1;
                                if (dst_aid >= 0 || src_aid >= 0)
                                {
                                    const bool len_const = in.op2 < old_ni && insts[in.op2].op == WF_IR_OP_ICONST;
                                    const uint64_t len64 = len_const ? aux[in.op2].imm_u64 : UINT64_C(999);
                                    const bool vol = (in.flags & BUSTER_WF_IR_F_VOLATILE) != 0u;
                                    const bool dst_ok =
                                        dst_aid < 0 || (!scalar_only && !vol && len_const &&
                                                        (uint64_t)ptr_off[in.op0] + len64 <= (uint64_t)objs[dst_aid].size);
                                    const bool src_ok =
                                        src_aid < 0 || (!scalar_only && !vol && len_const &&
                                                        (uint64_t)ptr_off[in.op1] + len64 <= (uint64_t)objs[src_aid].size);
                                    if (!dst_ok)
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, dst_aid);
                                    }
                                    if (!src_ok)
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, src_aid);
                                    }
                                    if (dst_ok && src_ok)
                                    {
                                        wf_promo_bit_set(special_bits, id);
                                        if (len64 > 0u)
                                        {
                                            const uint32_t len = (uint32_t)len64;
                                            if (dst_aid >= 0)
                                            {
                                                const uint32_t doff = ptr_off[in.op0];
                                                objs[dst_aid].split_pts |= UINT64_C(1) << doff;
                                                if (doff + len < (uint32_t)objs[dst_aid].size)
                                                {
                                                    objs[dst_aid].split_pts |= UINT64_C(1) << (doff + len);
                                                }
                                            }
                                            if (src_aid >= 0)
                                            {
                                                const uint32_t soff = ptr_off[in.op1];
                                                objs[src_aid].split_pts |= UINT64_C(1) << soff;
                                                if (soff + len < (uint32_t)objs[src_aid].size)
                                                {
                                                    objs[src_aid].split_pts |= UINT64_C(1) << (soff + len);
                                                }
                                            }
                                            if (dst_aid >= 0 && src_aid >= 0)
                                            {
                                                if (edge_count == edge_cap && edge_cap < max_edges)
                                                {
                                                    WfPromoCopyEdge* const ne = (WfPromoCopyEdge*)wf_opt_ir_arena_alloc(
                                                        scratch, (size_t)max_edges * sizeof(WfPromoCopyEdge), 64u);
                                                    if (ne != NULL)
                                                    {
                                                        memcpy(ne, edges, (size_t)edge_count * sizeof(WfPromoCopyEdge));
                                                        edges = ne;
                                                        edge_cap = max_edges;
                                                    }
                                                    else
                                                    {
                                                        ok = false;
                                                        scratch_ok = false;
                                                    }
                                                }
                                                if (ok && edge_count < edge_cap)
                                                {
                                                    edges[edge_count++] = (WfPromoCopyEdge){
                                                        .src_obj = (uint16_t)src_aid,
                                                        .dst_obj = (uint16_t)dst_aid,
                                                        .src_off = ptr_off[in.op1],
                                                        .dst_off = ptr_off[in.op0],
                                                        .len = (uint8_t)len,
                                                    };
                                                }
                                                else if (ok)
                                                {
                                                    wf_promo_kill_obj(objs, &alive_count, dst_aid);
                                                    wf_promo_kill_obj(objs, &alive_count, src_aid);
                                                }
                                            }
                                        }
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_MEMSET:
                            {
                                const int32_t aid = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                if (aid >= 0 && objs[aid].alive != 0u)
                                {
                                    const bool byte_const = in.op1 < old_ni && insts[in.op1].op == WF_IR_OP_ICONST;
                                    const bool len_const = in.op2 < old_ni && insts[in.op2].op == WF_IR_OP_ICONST;
                                    const uint64_t len64 = len_const ? aux[in.op2].imm_u64 : UINT64_C(999);
                                    if (scalar_only || (in.flags & BUSTER_WF_IR_F_VOLATILE) != 0u || !byte_const ||
                                        !len_const || (uint64_t)ptr_off[in.op0] + len64 > (uint64_t)objs[aid].size)
                                    {
                                        wf_promo_kill_obj(objs, &alive_count, aid);
                                    }
                                    else
                                    {
                                        wf_promo_bit_set(special_bits, id);
                                        if (len64 > 0u)
                                        {
                                            const uint32_t doff = ptr_off[in.op0];
                                            const uint32_t len = (uint32_t)len64;
                                            objs[aid].split_pts |= UINT64_C(1) << doff;
                                            if (doff + len < (uint32_t)objs[aid].size)
                                            {
                                                objs[aid].split_pts |= UINT64_C(1) << (doff + len);
                                            }
                                            if (aux[in.op1].imm_u64 != 0u)
                                            {
                                                any_nz_memset = true;
                                            }
                                        }
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_BITCAST:
                            {
                                if (in.ty != WF_IR_TY_PTR || scalar_only)
                                {
                                    wf_promo_kill_obj(objs, &alive_count,
                                                      wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0));
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, in.op0);
                                    wf_promo_kill_obj(
                                        objs, &alive_count,
                                        wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, in.op0));
                                }
                                break;
                            }
                            default:
                            {
                                const uint8_t rm = wf_ir_op_remap_tbl[op < WF_IR_OP_COUNT ? op : 0u];
                                if ((rm & 0x01u) != 0u)
                                {
                                    wf_promo_kill_obj(objs, &alive_count,
                                                      wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0));
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, in.op0);
                                    wf_promo_kill_obj(
                                        objs, &alive_count,
                                        wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, in.op0));
                                }
                                if ((rm & 0x02u) != 0u)
                                {
                                    wf_promo_kill_obj(objs, &alive_count,
                                                      wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op1));
                                    wf_promo_kill_obj(objs, &alive_count,
                                                      wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op2));
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, in.op1);
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, in.op2);
                                    wf_promo_kill_obj(
                                        objs, &alive_count,
                                        wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, in.op1));
                                    wf_promo_kill_obj(
                                        objs, &alive_count,
                                        wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, in.op2));
                                }
                                break;
                            }
                        }
                    }
                    i += step;
                }

                // Post-Pass-1b: call_args, phi_args & home_writes kill agg_src / unpack_ok via 1024-bit vpermi2b test.
                if (ok && has_agg_or_unpack && min_hot_id <= max_hot_id && (alive_count > 0u || unpacked_hit > 0u))
                {
                    const __m512i v_min_hot = _mm512_set1_epi32((int)min_hot_id);
                    const __m512i v_span_hot = _mm512_set1_epi32((int)(max_hot_id - min_hot_id));
                    const __m512i v_one = _mm512_set1_epi32(1);
                    const __m512i v_7 = _mm512_set1_epi32(7);
                    const uint32_t post_base = fast_hot_vec ? (min_hot_id & ~63u) : 0u;
                    const __m512i v_hot_base = _mm512_set1_epi32((int)post_base);
                    const uint8_t* const phb =
                        fast_hot_vec ? (const uint8_t*)(hot_bits + (post_base >> 6)) : (const uint8_t*)hot_bloom;
                    const __m512i v_hot_lo = _mm512_loadu_si512((const void*)phb);
                    const __m512i v_hot_hi = _mm512_loadu_si512((const void*)(phb + 64u));
                    if (fn->call_arg_count != 0u && (unpacked_hit > 0u || agg_src_bits != NULL))
                    {
                        const uint32_t* const ca = fn->call_args;
                        const uint32_t cn = fn->call_arg_count;
                        uint32_t agg_call_total = 0u;
                        uint32_t k = 0u;
                        for (; k + 16u <= cn; k += 16u)
                        {
                            const __m512i v = _mm512_loadu_si512((const void*)(ca + k));
                            const __mmask16 in_m = _mm512_mask_cmple_epu32_mask(
                                (__mmask16)0xFFFFu, _mm512_sub_epi32(v, v_min_hot), v_span_hot);
                            const __m512i rel = _mm512_sub_epi32(v, v_hot_base);
                            const __m512i bytes =
                                _mm512_permutex2var_epi8(v_hot_lo, _mm512_srli_epi32(rel, 3), v_hot_hi);
                            const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
                            uint32_t m = (uint32_t)_mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
                            while (BUSTER_UNLIKELY(m != 0u))
                            {
                                const uint32_t val = ca[k + (uint32_t)_tzcnt_u32(m)];
                                if (fast_hot_vec || wf_promo_bit_get(hot_bits, val))
                                {
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, val);
                                    if (agg_src_bits != NULL &&
                                        wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, val) >= 0)
                                    {
                                        agg_call_total += 1u;
                                    }
                                }
                                m = _blsr_u32(m);
                            }
                        }
                        for (; k < cn; k += 1u)
                        {
                            const uint32_t val = ca[k];
                            if (val >= min_hot_id && val <= max_hot_id && wf_promo_bit_get(hot_bits, val))
                            {
                                wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, val);
                                if (agg_src_bits != NULL &&
                                    wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, val) >= 0)
                                {
                                    agg_call_total += 1u;
                                }
                            }
                        }
                        if (BUSTER_UNLIKELY(agg_src_bits != NULL && agg_call_total != agg_call_seen &&
                                            first_agg_src_id < old_ni))
                        {
                            for (uint32_t ci = 0u; ci < first_agg_src_id; ci += 1u)
                            {
                                const uint8_t cop = insts[ci].op;
                                if (cop == WF_IR_OP_CALL || cop == WF_IR_OP_CALL_IND || cop == WF_IR_OP_SYSCALL)
                                {
                                    const uint32_t off = wf_ir_aux_lo(aux[ci].imm_u64);
                                    const uint32_t cnt = wf_ir_aux_hi(aux[ci].imm_u64);
                                    for (uint32_t ak = 0u; ak < cnt && off + ak < cn; ak += 1u)
                                    {
                                        wf_promo_kill_obj(
                                            objs, &alive_count,
                                            wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni,
                                                                 ca[off + ak]));
                                    }
                                }
                            }
                        }
                    }
                    if (fn->phi_arg_count != 0u)
                    {
                        const uint32_t* const pa = fn->phi_args;
                        const uint32_t pn = fn->phi_arg_count;
                        uint32_t k = 0u;
                        for (; k + 16u <= pn; k += 16u)
                        {
                            const __m512i v = _mm512_loadu_si512((const void*)(pa + k));
                            const __mmask16 in_m = _mm512_mask_cmple_epu32_mask(
                                (__mmask16)0xFFFFu, _mm512_sub_epi32(v, v_min_hot), v_span_hot);
                            const __m512i rel = _mm512_sub_epi32(v, v_hot_base);
                            const __m512i bytes =
                                _mm512_permutex2var_epi8(v_hot_lo, _mm512_srli_epi32(rel, 3), v_hot_hi);
                            const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
                            uint32_t m = (uint32_t)_mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
                            while (BUSTER_UNLIKELY(m != 0u))
                            {
                                const uint32_t val = pa[k + (uint32_t)_tzcnt_u32(m)];
                                if (fast_hot_vec || wf_promo_bit_get(hot_bits, val))
                                {
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, val);
                                    wf_promo_kill_obj(
                                        objs, &alive_count,
                                        wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, val));
                                }
                                m = _blsr_u32(m);
                            }
                        }
                        for (; k < pn; k += 1u)
                        {
                            const uint32_t val = pa[k];
                            if (val >= min_hot_id && val <= max_hot_id && wf_promo_bit_get(hot_bits, val))
                            {
                                wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, val);
                                wf_promo_kill_obj(
                                    objs, &alive_count,
                                    wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, val));
                            }
                        }
                    }
                    if (fn->home_write_count != 0u)
                    {
                        const WfOptHomeWrite* const hw = fn->home_writes;
                        const uint32_t hn = fn->home_write_count;
                        uint32_t k = 0u;
                        for (; k + 8u <= hn; k += 8u)
                        {
                            const __m512i v = _mm512_loadu_si512((const void*)(hw + k));
                            const __mmask16 in_m = _mm512_mask_cmple_epu32_mask(
                                (__mmask16)0xAAAAu, _mm512_sub_epi32(v, v_min_hot), v_span_hot);
                            const __m512i rel = _mm512_sub_epi32(v, v_hot_base);
                            const __m512i bytes =
                                _mm512_permutex2var_epi8(v_hot_lo, _mm512_srli_epi32(rel, 3), v_hot_hi);
                            const __m512i bmsk = _mm512_sllv_epi32(v_one, _mm512_and_si512(rel, v_7));
                            uint32_t m = (uint32_t)_mm512_mask_test_epi32_mask(in_m, bytes, bmsk);
                            while (BUSTER_UNLIKELY(m != 0u))
                            {
                                const uint32_t val = hw[k + ((uint32_t)_tzcnt_u32(m) >> 1)].val;
                                if (fast_hot_vec || wf_promo_bit_get(hot_bits, val))
                                {
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, val);
                                    wf_promo_kill_obj(
                                        objs, &alive_count,
                                        wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, val));
                                }
                                m = _blsr_u32(m);
                            }
                        }
                        for (; k < hn; k += 1u)
                        {
                            const uint32_t val = hw[k].val;
                            if (val >= min_hot_id && val <= max_hot_id && wf_promo_bit_get(hot_bits, val))
                            {
                                wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, val);
                                wf_promo_kill_obj(
                                    objs, &alive_count,
                                    wf_promo_get_agg_obj(agg_src_bits, agg_src_idx, agg_slots, old_ni, val));
                            }
                        }
                    }
                }

                // Skip Pass 2/3/4 completely if every candidate died and no unpackable consumer survived.
                if (ok && (alive_count > 0u || unpacked_hit > 0u))
                {
                    // Pass 2a: Propagate 64-bit split points symmetrically across promoted-to-promoted copy edges.
                    bool split_changed = edge_count > 0u && alive_count > 0u;
                    for (uint32_t iter = 0u; iter < 16u && split_changed; iter += 1u)
                    {
                        split_changed = false;
                        for (uint32_t e = 0u; e < edge_count; e += 1u)
                        {
                            const WfPromoCopyEdge ed = edges[e];
                            if (objs[ed.src_obj].alive != 0u && objs[ed.dst_obj].alive != 0u)
                            {
                                const uint64_t mask =
                                    ed.len >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << ed.len) - UINT64_C(1));
                                const uint64_t s_rel = (objs[ed.src_obj].split_pts >> ed.src_off) & mask;
                                const uint64_t d_rel = (objs[ed.dst_obj].split_pts >> ed.dst_off) & mask;
                                const uint64_t both = s_rel | d_rel;
                                const uint64_t s_new = objs[ed.src_obj].split_pts | (both << ed.src_off);
                                const uint64_t d_new = objs[ed.dst_obj].split_pts | (both << ed.dst_off);
                                if (s_new != objs[ed.src_obj].split_pts || d_new != objs[ed.dst_obj].split_pts)
                                {
                                    objs[ed.src_obj].split_pts = s_new;
                                    objs[ed.dst_obj].split_pts = d_new;
                                    split_changed = true;
                                }
                            }
                        }
                    }

                    // Pass 2b: Reject partial scalar overlaps & non-zero memset on f80 (iterates ONLY special_bits).
                    bool any_split = false;
                    for (uint32_t aid = 0u; aid < nobj && !any_split; aid += 1u)
                    {
                        any_split = objs[aid].alive != 0u && objs[aid].split_pts != UINT64_C(1);
                    }
                    if (alive_count > 0u && (any_split || any_nz_memset))
                    {
                        for (uint32_t id = wf_promo_next_set_bit(special_bits, 0u, old_ni);
                             id < old_ni && alive_count > 0u;
                             id = wf_promo_next_set_bit(special_bits, id + 1u, old_ni))
                        {
                            const WfOptInst in = insts[id];
                            if ((in.op == WF_IR_OP_LOAD || in.op == WF_IR_OP_STORE || in.op == WF_IR_OP_MEMSET) &&
                                in.op0 <= max_ptr_id && wf_promo_bit_get(ptr_bits, in.op0))
                            {
                                const int32_t aid = (int32_t)ptr_obj[in.op0];
                                if (objs[aid].alive != 0u)
                                {
                                    if (in.op == WF_IR_OP_MEMSET)
                                    {
                                        if (aux[in.op1].imm_u64 != 0u)
                                        {
                                            const uint32_t off = ptr_off[in.op0];
                                            const uint32_t len = (uint32_t)aux[in.op2].imm_u64;
                                            for (uint32_t b_off = off; b_off < off + len; b_off += 1u)
                                            {
                                                if (((uint32_t)ty_masks[objs[aid].ty_off + b_off] &
                                                     (UINT32_C(1) << WF_IR_TY_F80)) != 0u)
                                                {
                                                    wf_promo_kill_obj(objs, &alive_count, aid);
                                                }
                                            }
                                        }
                                    }
                                    else
                                    {
                                        const uint32_t off = ptr_off[in.op0];
                                        const uint8_t ty =
                                            in.op == WF_IR_OP_LOAD ? in.ty : wf_promo_val_ty(fn, in.op1);
                                        const uint32_t sz = wf_ir_type_bytes(ty);
                                        if ((objs[aid].split_pts & wf_promo_interior_mask(off, sz)) != 0u)
                                        {
                                            wf_promo_kill_obj(objs, &alive_count, aid);
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Pass 2c: Tile each surviving object into <= BUSTER_WF_PROMO_MAX_PIECES typed pieces.
                    WfPromoPiece* pieces = NULL;
                    uint32_t total_pieces = 0u;
                    uint32_t promoted_count = 0u;
                    if (alive_count > 0u)
                    {
                        pieces = (WfPromoPiece*)wf_opt_ir_arena_alloc(
                            scratch, (size_t)alive_count * BUSTER_WF_PROMO_MAX_PIECES * sizeof(WfPromoPiece), 64u);
                        ok = pieces != NULL;
                        scratch_ok = scratch_ok && ok;
                    }

                    for (uint32_t aid = 0u; aid < nobj && ok && alive_count > 0u; aid += 1u)
                    {
                        WfPromoObj* const o = &objs[aid];
                        if (o->alive == 0u || (o->scalar_bytes == 0u && o->size > 16u && (o->abi_hints & 0x1Cu) == 0u))
                        {
                            o->alive = 0u;
                            continue;
                        }
                        o->piece_first = total_pieces;
                        uint32_t pcnt = 0u;
                        bool valid = true;
                        uint64_t pts = o->split_pts & wf_promo_range_mask(0u, o->size);
                        pts |= UINT64_C(1);
                        while (pts != 0u && valid)
                        {
                            const uint32_t seg_start = (uint32_t)_tzcnt_u64(pts);
                            pts = _blsr_u64(pts);
                            const uint32_t seg_end = pts != 0u ? (uint32_t)_tzcnt_u64(pts) : (uint32_t)o->size;
                            const uint32_t seg_len = seg_end - seg_start;
                            const uint32_t tmask = (uint32_t)ty_masks[o->ty_off + seg_start];
                            const bool is_whole_vec =
                                seg_start == 0u &&
                                ((seg_len == 16u && (o->abi_hints & 4u) != 0u) ||
                                 (seg_len == 32u && (o->abi_hints & 8u) != 0u &&
                                  (wf_ir_type_isa(WF_IR_TY_V256) & ~fn->isa) == 0u) ||
                                 (seg_len == 64u && (o->abi_hints & 16u) != 0u &&
                                  (wf_ir_type_isa(WF_IR_TY_V512) & ~fn->isa) == 0u));
                            if (tmask != 0u)
                            {
                                if (!wf_promo_types_compat(tmask, seg_len) || pcnt >= BUSTER_WF_PROMO_MAX_PIECES)
                                {
                                    valid = false;
                                }
                                else
                                {
                                    pieces[total_pieces + pcnt] = (WfPromoPiece){
                                        .off = (uint8_t)seg_start,
                                        .size = (uint8_t)seg_len,
                                        .ty = wf_promo_canon_ty(tmask, seg_start, seg_len, o->abi_hints, fn->isa),
                                        .home = UINT32_MAX,
                                        .def_bb = UINT32_MAX,
                                        .def_val = none,
                                    };
                                    pcnt += 1u;
                                }
                            }
                            else if (is_whole_vec)
                            {
                                if (pcnt >= BUSTER_WF_PROMO_MAX_PIECES)
                                {
                                    valid = false;
                                }
                                else
                                {
                                    pieces[total_pieces + pcnt] = (WfPromoPiece){
                                        .off = 0u,
                                        .size = (uint8_t)seg_len,
                                        .ty = seg_len == 16u ? (uint8_t)WF_IR_TY_V128
                                              : seg_len == 32u ? (uint8_t)WF_IR_TY_V256
                                                               : (uint8_t)WF_IR_TY_V512,
                                        .home = UINT32_MAX,
                                        .def_bb = UINT32_MAX,
                                        .def_val = none,
                                    };
                                    pcnt += 1u;
                                }
                            }
                            else
                            {
                                uint32_t cur = seg_start;
                                while (cur < seg_end && valid)
                                {
                                    const uint32_t rem = seg_end - cur;
                                    const uint32_t to_eb = cur < 16u ? 8u - (cur & 7u) : 8u;
                                    const uint32_t cap = rem < to_eb ? rem : to_eb;
                                    const uint32_t w = cap >= 8u ? 8u : cap >= 4u ? 4u : cap >= 2u ? 2u : 1u;
                                    if (pcnt >= BUSTER_WF_PROMO_MAX_PIECES)
                                    {
                                        valid = false;
                                    }
                                    else
                                    {
                                        pieces[total_pieces + pcnt] = (WfPromoPiece){
                                            .off = (uint8_t)cur,
                                            .size = (uint8_t)w,
                                            .ty = wf_promo_canon_ty(0u, cur, w, o->abi_hints, fn->isa),
                                            .home = UINT32_MAX,
                                            .def_bb = UINT32_MAX,
                                            .def_val = none,
                                        };
                                        pcnt += 1u;
                                        cur += w;
                                    }
                                }
                            }
                        }
                        if (valid && pcnt > 0u)
                        {
                            o->piece_count = (uint8_t)pcnt;
                            total_pieces += pcnt;
                            promoted_count += 1u;
                        }
                        else
                        {
                            o->alive = 0u;
                            o->piece_count = 0u;
                        }
                    }

                    // Re-validate copy edges: keep both valid only if pieces align 1-to-1; else reject mismatched dst.
                    for (uint32_t e = 0u; e < edge_count && ok && promoted_count > 0u; e += 1u)
                    {
                        const WfPromoCopyEdge ed = edges[e];
                        const WfPromoObj* const so = &objs[ed.src_obj];
                        const WfPromoObj* const do_ = &objs[ed.dst_obj];
                        if (so->alive != 0u && do_->alive != 0u)
                        {
                            bool match = true;
                            for (uint32_t k = 0u; k < (uint32_t)so->piece_count && match; k += 1u)
                            {
                                const WfPromoPiece sp = pieces[so->piece_first + k];
                                if ((uint32_t)sp.off >= (uint32_t)ed.src_off &&
                                    (uint32_t)sp.off + (uint32_t)sp.size <= (uint32_t)ed.src_off + (uint32_t)ed.len)
                                {
                                    const uint32_t doff = (uint32_t)ed.dst_off + ((uint32_t)sp.off - (uint32_t)ed.src_off);
                                    if (wf_promo_find_piece(pieces, do_, doff, sp.size) == UINT32_MAX)
                                    {
                                        match = false;
                                    }
                                }
                            }
                            if (!match)
                            {
                                objs[ed.dst_obj].alive = 0u;
                                promoted_count -= 1u;
                            }
                        }
                    }

                    // Finalize unpackable PARAM/CALLs (iterates ONLY special_bits; skipped when unpacked_hit == 0).
                    if (ok && unpacked_hit > 0u)
                    {
                        for (uint32_t id = wf_promo_next_set_bit(special_bits, 0u, old_ni);
                             id < old_ni && unpacked_hit > 0u;
                             id = wf_promo_next_set_bit(special_bits, id + 1u, old_ni))
                        {
                            const WfOptInst in = insts[id];
                            if (in.op == WF_IR_OP_AGG_STORE && in.op1 < old_ni && unpack_ok[in.op1] != 0u)
                            {
                                const uint32_t sz = wf_ir_aux_lo(aux[id].imm_u64);
                                const int32_t dst_aid = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                if (dst_aid < 0 || objs[dst_aid].alive == 0u)
                                {
                                    if (!wf_promo_ext_agg_store_ok(fn, id, in.op1, sz))
                                    {
                                        wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni,
                                                              in.op1);
                                    }
                                }
                                else
                                {
                                    const WfOptInst sin = insts[in.op1];
                                    const uint8_t cls =
                                        sin.op == WF_IR_OP_PARAM
                                            ? (uint8_t)(aux[in.op1].meta >> BUSTER_WF_IR_ABI_SHIFT)
                                            : wf_promo_call_ret_abi(fn, in.op1);
                                    if (wf_ir_abi_part(cls, 0u) == 3u)
                                    {
                                        const uint32_t pb = wf_ir_abi_part_bytes(cls);
                                        if (wf_promo_find_piece(pieces, &objs[dst_aid], ptr_off[in.op0], pb) ==
                                            UINT32_MAX)
                                        {
                                            wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni,
                                                                  in.op1);
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Reject promoted objects whose AGG_LOAD feeds a VEC16/32/64 arg/ret or >8B AGG_GET,
                    // or whose AGG_STORE receives a >8B AGG_MAKE without a matching whole piece (iterates ONLY special_bits).
                    bool vec_rejected = false;
                    if (ok && need_vec_check && promoted_count > 0u)
                    {
                        for (uint32_t j = wf_promo_next_set_bit(special_bits, 0u, old_ni);
                             j < old_ni && promoted_count > 0u;
                             j = wf_promo_next_set_bit(special_bits, j + 1u, old_ni))
                        {
                            const WfOptInst in = insts[j];
                            if (in.op == WF_IR_OP_RET)
                            {
                                const int32_t slot = wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, in.op0);
                                if (slot >= 0)
                                {
                                    const WfPromoAggSlot as = agg_slots[slot];
                                    const int32_t aid = (int32_t)as.obj;
                                    if (objs[aid].alive != 0u)
                                    {
                                        const uint8_t cls = (uint8_t)(aux[j].meta >> BUSTER_WF_IR_ABI_SHIFT);
                                        if (wf_ir_abi_part(cls, 0u) == 3u &&
                                            wf_promo_find_piece(pieces, &objs[aid], as.off,
                                                                wf_ir_abi_part_bytes(cls)) == UINT32_MAX)
                                        {
                                            objs[aid].alive = 0u;
                                            promoted_count -= 1u;
                                            vec_rejected = true;
                                        }
                                    }
                                }
                            }
                            else if (in.op == WF_IR_OP_CALL || in.op == WF_IR_OP_CALL_IND)
                            {
                                const uint32_t off = wf_ir_aux_lo(aux[j].imm_u64);
                                const uint32_t cnt = wf_ir_aux_hi(aux[j].imm_u64);
                                for (uint32_t k = 0u; k < cnt && off + k < fn->call_arg_count; k += 1u)
                                {
                                    const uint32_t av = fn->call_args[off + k];
                                    const int32_t slot = wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, av);
                                    if (slot >= 0)
                                    {
                                        const WfPromoAggSlot as = agg_slots[slot];
                                        const int32_t aid = (int32_t)as.obj;
                                        if (objs[aid].alive != 0u)
                                        {
                                            const uint8_t cls = wf_promo_call_arg_abi(fn, j, k);
                                            if (wf_ir_abi_part(cls, 0u) == 3u &&
                                                wf_promo_find_piece(pieces, &objs[aid], as.off,
                                                                    wf_ir_abi_part_bytes(cls)) == UINT32_MAX)
                                            {
                                                objs[aid].alive = 0u;
                                                promoted_count -= 1u;
                                                vec_rejected = true;
                                            }
                                        }
                                    }
                                }
                            }
                            else if (in.op == WF_IR_OP_AGG_GET && wf_ir_type_bytes(in.ty) > 8u)
                            {
                                const int32_t slot = wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, in.op0);
                                if (slot >= 0)
                                {
                                    const WfPromoAggSlot as = agg_slots[slot];
                                    const int32_t aid = (int32_t)as.obj;
                                    if (objs[aid].alive != 0u)
                                    {
                                        const uint32_t goff = wf_ir_aux_lo(aux[j].imm_u64);
                                        const uint32_t nb = wf_ir_type_bytes(in.ty);
                                        const uint32_t pi =
                                            wf_promo_find_piece(pieces, &objs[aid], (uint32_t)as.off + goff, nb);
                                        if (pi == UINT32_MAX ||
                                            !wf_promo_types_compat((UINT32_C(1) << pieces[pi].ty) | (UINT32_C(1) << in.ty),
                                                                   nb))
                                        {
                                            objs[aid].alive = 0u;
                                            promoted_count -= 1u;
                                            vec_rejected = true;
                                        }
                                    }
                                }
                            }
                            else if (in.op == WF_IR_OP_AGG_STORE && in.op1 < old_ni &&
                                     insts[in.op1].op == WF_IR_OP_AGG_MAKE)
                            {
                                const int32_t aid = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                if (aid >= 0 && objs[aid].alive != 0u)
                                {
                                    const uint8_t t0 = wf_promo_val_ty(fn, insts[in.op1].op0);
                                    const uint32_t b0 = wf_ir_type_bytes(t0);
                                    if (b0 > 8u)
                                    {
                                        const uint32_t off0 = wf_ir_aux_hi(aux[in.op1].imm_u64);
                                        const uint32_t pi =
                                            wf_promo_find_piece(pieces, &objs[aid], ptr_off[in.op0] + off0, b0);
                                        if (pi == UINT32_MAX ||
                                            !wf_promo_types_compat((UINT32_C(1) << pieces[pi].ty) | (UINT32_C(1) << t0),
                                                                   b0))
                                        {
                                            objs[aid].alive = 0u;
                                            promoted_count -= 1u;
                                            vec_rejected = true;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if (ok && vec_rejected && unpacked_hit > 0u)
                    {
                        for (uint32_t j = wf_promo_next_set_bit(special_bits, 0u, old_ni);
                             j < old_ni && unpacked_hit > 0u;
                             j = wf_promo_next_set_bit(special_bits, j + 1u, old_ni))
                        {
                            const WfOptInst in = insts[j];
                            if (in.op == WF_IR_OP_AGG_STORE && in.op1 < old_ni && unpack_ok[in.op1] != 0u)
                            {
                                const uint32_t sz = wf_ir_aux_lo(aux[j].imm_u64);
                                const int32_t dst_aid = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                if ((dst_aid < 0 || objs[dst_aid].alive == 0u) &&
                                    !wf_promo_ext_agg_store_ok(fn, j, in.op1, sz))
                                {
                                    wf_promo_clear_unpack(unpack_ok, &unpack_cand_count, &unpacked_hit, old_ni, in.op1);
                                }
                            }
                        }
                    }

                    if (ok && (promoted_count > 0u || unpacked_hit > 0u))
                    {
                        // Pass 3: Determine 0-home (single-block, never-written, or single-def-block dominating)
                        // vs 1-home per piece via a single flat word-loop over special_bits.
                        bool blocks_seq = true;
                        uint32_t expect_off = 0u;
                        for (uint32_t b = 0u; b < old_nb; b += 1u)
                        {
                            if (fn->blocks[b].inst_off != expect_off)
                            {
                                blocks_seq = false;
                            }
                            expect_off += fn->blocks[b].inst_count;
                        }
                        const uint32_t p_alloc = total_pieces == 0u ? 1u : total_pieces;
                        uint32_t* const p_first_bb =
                            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                        uint32_t* const p_def_bb =
                            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                        uint32_t* const p_first_read_bb =
                            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                        uint32_t* const p_last_read_bb =
                            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                        uint32_t* const p_last_dom_bb =
                            (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                        uint8_t* const p_multi_bb = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)p_alloc, 64u);
                        uint8_t* const p_multi_def = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)p_alloc, 64u);
                        uint8_t* const p_dom_ok = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)p_alloc, 64u);
                        uint32_t* inst_bb_map = NULL;
                        uint8_t stack_in_loop[64];
                        uint8_t* obj_in_loop = stack_in_loop;
                        uint32_t total_snaps = 0u;
                        uint32_t est_piece_reads = 0u;
                        uint32_t est_piece_writes = 0u;
                        bool stored_old_home = false;
                        bool has_ext_expand = false;
                        bool has_2op_cast = false;
                        bool has_fwd_store = false;

                        ok = p_first_bb != NULL && p_def_bb != NULL && p_first_read_bb != NULL &&
                             p_last_read_bb != NULL && p_last_dom_bb != NULL && p_multi_bb != NULL &&
                             p_multi_def != NULL && p_dom_ok != NULL;
                        if (ok && nobj > 64u)
                        {
                            obj_in_loop = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nobj, 64u);
                            ok = obj_in_loop != NULL;
                        }
                        else if (ok && nobj > 0u)
                        {
                            memset(stack_in_loop, 0, (size_t)nobj);
                        }
                        if (ok && !blocks_seq && promoted_count > 0u)
                        {
                            inst_bb_map =
                                (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)old_ni * sizeof(uint32_t), 64u);
                            ok = inst_bb_map != NULL;
                            if (ok)
                            {
                                for (uint32_t b = 0u; b < old_nb; b += 1u)
                                {
                                    const uint32_t b0 = fn->blocks[b].inst_off;
                                    const uint32_t b1 = b0 + fn->blocks[b].inst_count;
                                    for (uint32_t k = b0; k < b1; k += 1u)
                                    {
                                        inst_bb_map[k] = b;
                                    }
                                }
                            }
                        }
                        scratch_ok = scratch_ok && ok;
                        if (ok)
                        {
                            if (total_pieces > 0u)
                            {
                                memset(p_first_bb, 0xFF, (size_t)total_pieces * sizeof(uint32_t));
                                memset(p_def_bb, 0xFF, (size_t)total_pieces * sizeof(uint32_t));
                                memset(p_first_read_bb, 0xFF, (size_t)total_pieces * sizeof(uint32_t));
                                memset(p_last_read_bb, 0xFF, (size_t)total_pieces * sizeof(uint32_t));
                                memset(p_last_dom_bb, 0xFF, (size_t)total_pieces * sizeof(uint32_t));
                                memset(p_dom_ok, 1, (size_t)total_pieces);
                            }
                            const bool bb0_has_preds = fn->blocks[0].pred_count > 0u;
                            uint32_t prom_load_cnt = 0u;
                            if (promoted_count > 0u)
                            {
                                uint32_t cur_b = 0u;
                                uint32_t cur_b1 = fn->blocks[0].inst_off + fn->blocks[0].inst_count;
                                for (uint32_t w = 0u; w < bit_words; w += 1u)
                                {
                                    uint64_t word = special_bits[w];
                                    while (word != 0u)
                                    {
                                        const uint32_t id = (w << 6) + (uint32_t)_tzcnt_u64(word);
                                        word = _blsr_u64(word);
                                        if (id >= old_ni)
                                        {
                                            break;
                                        }
                                        uint32_t b = 0u;
                                        if (blocks_seq)
                                        {
                                            while (id >= cur_b1 && cur_b + 1u < old_nb)
                                            {
                                                cur_b += 1u;
                                                cur_b1 = fn->blocks[cur_b].inst_off + fn->blocks[cur_b].inst_count;
                                            }
                                            b = cur_b;
                                        }
                                        else
                                        {
                                            b = inst_bb_map[id];
                                        }
                                        const uint8_t in_loop = fn->blocks[b].loop_depth != 0u ? 1u : 0u;
                                        const WfOptInst in = insts[id];
                                        int32_t r_aid = -1;
                                        uint32_t r_off = 0u;
                                        uint32_t r_len = 0u;
                                        int32_t w_aid = -1;
                                        uint32_t w_off = 0u;
                                        uint32_t w_len = 0u;
                                        if (in.op == WF_IR_OP_LOAD)
                                        {
                                            const int32_t a = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                            if (a >= 0 && objs[a].alive != 0u)
                                            {
                                                r_aid = a;
                                                r_off = ptr_off[in.op0];
                                                r_len = wf_ir_type_bytes(in.ty);
                                                prom_load_cnt += 1u;
                                                const uint32_t lpi =
                                                    wf_promo_find_piece(pieces, &objs[a], r_off, r_len);
                                                if (lpi != UINT32_MAX && pieces[lpi].ty != in.ty &&
                                                    ((pieces[lpi].ty == WF_IR_TY_PTR && in.ty == WF_IR_TY_F64) ||
                                                     (pieces[lpi].ty == WF_IR_TY_F64 && in.ty == WF_IR_TY_PTR)))
                                                {
                                                    has_2op_cast = true;
                                                }
                                            }
                                        }
                                        else if (in.op == WF_IR_OP_STORE)
                                        {
                                            const int32_t a = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                            if (a >= 0 && objs[a].alive != 0u)
                                            {
                                                const uint8_t vty = wf_promo_val_ty(fn, in.op1);
                                                w_aid = a;
                                                w_off = ptr_off[in.op0];
                                                w_len = wf_ir_type_bytes(vty);
                                                const uint32_t spi =
                                                    wf_promo_find_piece(pieces, &objs[a], w_off, w_len);
                                                if (spi != UINT32_MAX && pieces[spi].ty != vty &&
                                                    ((vty == WF_IR_TY_PTR && pieces[spi].ty == WF_IR_TY_F64) ||
                                                     (vty == WF_IR_TY_F64 && pieces[spi].ty == WF_IR_TY_PTR)))
                                                {
                                                    has_2op_cast = true;
                                                }
                                                if (in.op1 >= old_ni && in.op1 != none)
                                                {
                                                    stored_old_home = true;
                                                }
                                                else if (in.op1 > id && in.op1 < old_ni)
                                                {
                                                    has_fwd_store = true;
                                                }
                                            }
                                        }
                                        else if (in.op == WF_IR_OP_AGG_LOAD)
                                        {
                                            const int32_t slot =
                                                wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, id);
                                            if (slot >= 0)
                                            {
                                                const WfPromoAggSlot as = agg_slots[slot];
                                                const int32_t a = (int32_t)as.obj;
                                                if (objs[a].alive != 0u)
                                                {
                                                    r_aid = a;
                                                    r_off = as.off;
                                                    r_len = as.sz;
                                                    agg_slots[slot].snap_off = total_snaps;
                                                    total_snaps += (uint32_t)objs[r_aid].piece_count;
                                                }
                                            }
                                        }
                                        else if (in.op == WF_IR_OP_AGG_STORE)
                                        {
                                            const int32_t a = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                            if (a >= 0 && objs[a].alive != 0u)
                                            {
                                                w_aid = a;
                                                w_off = ptr_off[in.op0];
                                                w_len = wf_ir_aux_lo(aux[id].imm_u64);
                                                has_ext_expand = true;
                                                if (in.op1 < old_ni && (insts[in.op1].op == WF_IR_OP_AGG_MAKE ||
                                                                        insts[in.op1].op == WF_IR_OP_AGG_MAKE2))
                                                {
                                                    const WfOptInst min = insts[in.op1];
                                                    if ((min.op0 >= old_ni && min.op0 != none) ||
                                                        (min.op == WF_IR_OP_AGG_MAKE2 && min.op1 >= old_ni &&
                                                         min.op1 != none))
                                                    {
                                                        stored_old_home = true;
                                                    }
                                                }
                                            }
                                        }
                                        else if (in.op == WF_IR_OP_MEMCPY || in.op == WF_IR_OP_MEMMOVE)
                                        {
                                            const int32_t da = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                            const int32_t sa = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op1);
                                            if ((da >= 0 && objs[da].alive != 0u) || (sa >= 0 && objs[sa].alive != 0u))
                                            {
                                                const uint32_t len = (uint32_t)aux[in.op2].imm_u64;
                                                has_ext_expand = true;
                                                if (da >= 0 && objs[da].alive != 0u)
                                                {
                                                    w_aid = da;
                                                    w_off = ptr_off[in.op0];
                                                    w_len = len;
                                                }
                                                if (sa >= 0 && objs[sa].alive != 0u)
                                                {
                                                    r_aid = sa;
                                                    r_off = ptr_off[in.op1];
                                                    r_len = len;
                                                }
                                            }
                                        }
                                        else if (in.op == WF_IR_OP_MEMSET)
                                        {
                                            const int32_t a = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                            if (a >= 0 && objs[a].alive != 0u)
                                            {
                                                w_aid = a;
                                                w_off = ptr_off[in.op0];
                                                w_len = (uint32_t)aux[in.op2].imm_u64;
                                                has_ext_expand = true;
                                            }
                                        }
                                        if (r_aid >= 0 && r_len > 0u)
                                        {
                                            obj_in_loop[r_aid] |= in_loop;
                                            const WfPromoObj* const o = &objs[r_aid];
                                            for (uint32_t k = 0u; k < (uint32_t)o->piece_count; k += 1u)
                                            {
                                                const uint32_t pi = o->piece_first + k;
                                                const WfPromoPiece p = pieces[pi];
                                                if ((uint32_t)p.off >= r_off &&
                                                    (uint32_t)p.off + (uint32_t)p.size <= r_off + r_len)
                                                {
                                                    est_piece_reads += 1u;
                                                    if (p_first_bb[pi] == UINT32_MAX)
                                                    {
                                                        p_first_bb[pi] = b;
                                                    }
                                                    else if (p_first_bb[pi] != b)
                                                    {
                                                        p_multi_bb[pi] = 1u;
                                                    }
                                                    if (p_first_read_bb[pi] == UINT32_MAX)
                                                    {
                                                        p_first_read_bb[pi] = b;
                                                    }
                                                    p_last_read_bb[pi] = b;
                                                    if (blocks_seq && p_multi_def[pi] == 0u && p_dom_ok[pi] != 0u &&
                                                        p_def_bb[pi] != UINT32_MAX && p_def_bb[pi] != b &&
                                                        p_last_dom_bb[pi] != b)
                                                    {
                                                        if (wf_promo_dom_bounded(fn->blocks, fn->preds, p_def_bb[pi], b))
                                                        {
                                                            p_last_dom_bb[pi] = b;
                                                        }
                                                        else
                                                        {
                                                            p_dom_ok[pi] = 0u;
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                        if (w_aid >= 0 && w_len > 0u)
                                        {
                                            obj_in_loop[w_aid] |= in_loop;
                                            const WfPromoObj* const o = &objs[w_aid];
                                            for (uint32_t k = 0u; k < (uint32_t)o->piece_count; k += 1u)
                                            {
                                                const uint32_t pi = o->piece_first + k;
                                                const WfPromoPiece p = pieces[pi];
                                                if ((uint32_t)p.off >= w_off &&
                                                    (uint32_t)p.off + (uint32_t)p.size <= w_off + w_len)
                                                {
                                                    est_piece_writes += 1u;
                                                    if (p_first_bb[pi] == UINT32_MAX)
                                                    {
                                                        p_first_bb[pi] = b;
                                                    }
                                                    else if (p_first_bb[pi] != b)
                                                    {
                                                        p_multi_bb[pi] = 1u;
                                                    }
                                                    if (p_def_bb[pi] == UINT32_MAX)
                                                    {
                                                        p_def_bb[pi] = b;
                                                        if (p_last_read_bb[pi] == b && (b > 0u || bb0_has_preds))
                                                        {
                                                            p_multi_def[pi] = 1u;
                                                            p_multi_bb[pi] = 1u;
                                                        }
                                                    }
                                                    else if (p_def_bb[pi] != b)
                                                    {
                                                        p_multi_def[pi] = 1u;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Fix C: Budget ONLY true multi-def / non-dominated cross-block homes; single-block,
                            // never-written, and single-def-block dominating pieces are 0-home pure SSA (unlimited).
                            uint8_t stack_need_h[64];
                            uint8_t* obj_need_h = stack_need_h;
                            if (promoted_count > 0u && nobj > 64u)
                            {
                                obj_need_h = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nobj, 64u);
                                ok = obj_need_h != NULL;
                                scratch_ok = scratch_ok && ok;
                            }
                            uint32_t total_want_h = 0u;
                            for (uint32_t aid = 0u; aid < nobj && ok && promoted_count > 0u; aid += 1u)
                            {
                                uint32_t nh = 0u;
                                const WfPromoObj* const o = &objs[aid];
                                if (o->alive != 0u)
                                {
                                    for (uint32_t k = 0u; k < (uint32_t)o->piece_count; k += 1u)
                                    {
                                        const uint32_t pi = o->piece_first + k;
                                        if (p_multi_bb[pi] != 0u && p_def_bb[pi] != UINT32_MAX)
                                        {
                                            const bool dom_single =
                                                p_multi_def[pi] == 0u && p_dom_ok[pi] != 0u &&
                                                (p_first_read_bb[pi] == UINT32_MAX ||
                                                 p_first_read_bb[pi] >= p_def_bb[pi]) &&
                                                (blocks_seq || p_def_bb[pi] == 0u);
                                            if (!dom_single)
                                            {
                                                nh += 1u;
                                            }
                                        }
                                    }
                                }
                                obj_need_h[aid] = (uint8_t)nh;
                                total_want_h += nh;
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
                            if (ok && total_want_h > max_add_h)
                            {
                                uint32_t used_h = 0u;
                                bool budget_dropped = false;
                                // Priority: (0) in-loop 1-2pc, (1) cold 1-2pc, (2) in-loop >2pc, (3) cold >2pc.
                                for (uint32_t pass = 0u; pass < 4u; pass += 1u)
                                {
                                    for (uint32_t aid = 0u; aid < nobj; aid += 1u)
                                    {
                                        const uint32_t nh = obj_need_h[aid];
                                        if (objs[aid].alive == 0u || nh == 0u)
                                        {
                                            continue;
                                        }
                                        const bool small = nh <= 2u;
                                        const bool hot = obj_in_loop[aid] != 0u;
                                        const uint32_t prio = (small ? 0u : 2u) | (hot ? 0u : 1u);
                                        if (prio == pass)
                                        {
                                            if (used_h + nh <= max_add_h)
                                            {
                                                used_h += nh;
                                            }
                                            else
                                            {
                                                objs[aid].alive = 0u;
                                                promoted_count -= 1u;
                                                budget_dropped = true;
                                            }
                                        }
                                    }
                                }
                                if (budget_dropped && unpacked_hit > 0u)
                                {
                                    for (uint32_t w = 0u; w < bit_words && unpacked_hit > 0u; w += 1u)
                                    {
                                        uint64_t word = special_bits[w];
                                        while (word != 0u && unpacked_hit > 0u)
                                        {
                                            const uint32_t j = (w << 6) + (uint32_t)_tzcnt_u64(word);
                                            word = _blsr_u64(word);
                                            if (j < old_ni)
                                            {
                                                const WfOptInst in = insts[j];
                                                if (in.op == WF_IR_OP_AGG_STORE && in.op1 < old_ni &&
                                                    unpack_ok[in.op1] != 0u)
                                                {
                                                    const uint32_t sz = wf_ir_aux_lo(aux[j].imm_u64);
                                                    const int32_t dst_aid =
                                                        wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                    if ((dst_aid < 0 || objs[dst_aid].alive == 0u) &&
                                                        !wf_promo_ext_agg_store_ok(fn, j, in.op1, sz))
                                                    {
                                                        wf_promo_clear_unpack(unpack_ok, &unpack_cand_count,
                                                                              &unpacked_hit, old_ni, in.op1);
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            const uint32_t unpacked_count = unpacked_hit;

                            uint32_t added_homes = 0u;
                            uint32_t dom_def_count = 0u;
                            bool has_standalone_alive = false;
                            for (uint32_t aid = 0u; aid < nobj && ok && promoted_count > 0u; aid += 1u)
                            {
                                const WfPromoObj* const o = &objs[aid];
                                if (o->alive == 0u)
                                {
                                    continue;
                                }
                                if (o->alloca_iid != none)
                                {
                                    has_standalone_alive = true;
                                }
                                for (uint32_t k = 0u; k < (uint32_t)o->piece_count; k += 1u)
                                {
                                    const uint32_t pi = o->piece_first + k;
                                    if (p_multi_bb[pi] != 0u && p_def_bb[pi] != UINT32_MAX)
                                    {
                                        const bool dom_single =
                                            p_multi_def[pi] == 0u && p_dom_ok[pi] != 0u &&
                                            (p_first_read_bb[pi] == UINT32_MAX || p_first_read_bb[pi] >= p_def_bb[pi]) &&
                                            (blocks_seq || p_def_bb[pi] == 0u);
                                        if (dom_single)
                                        {
                                            pieces[pi].def_bb = p_def_bb[pi];
                                            dom_def_count += 1u;
                                        }
                                        else
                                        {
                                            pieces[pi].home = old_nh + added_homes;
                                            added_homes += 1u;
                                        }
                                    }
                                }
                            }
                            bool all_late_promoted =
                                has_late_subs && late_small_count == ssa_hint->late_sub_count && promoted_count > 0u;
                            for (uint32_t lk = first_late_obj; lk < nobj && all_late_promoted; lk += 1u)
                            {
                                all_late_promoted = objs[lk].alive != 0u;
                            }
                            if (all_late_promoted)
                            {
                                wf_promo_bit_set(special_bits, late_id);
                                has_standalone_alive = true;
                            }

                            const bool has_rewrite_work =
                                unpacked_count > 0u ||
                                (promoted_count > 0u &&
                                 (has_standalone_alive || est_piece_reads > 0u || est_piece_writes > 0u));

                            // Build O(1) per-block linked list of single-def-block dominating pieces (when any exist).
                            uint32_t* dom_def_head = NULL;
                            uint32_t* dom_def_next = NULL;
                            if (ok && has_rewrite_work && dom_def_count > 0u)
                            {
                                dom_def_head =
                                    (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)old_nb * sizeof(uint32_t), 64u);
                                dom_def_next =
                                    (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                                ok = dom_def_head != NULL && dom_def_next != NULL;
                                scratch_ok = scratch_ok && ok;
                                if (ok)
                                {
                                    memset(dom_def_head, 0xFF, (size_t)old_nb * sizeof(uint32_t));
                                    for (uint32_t pi = 0u; pi < total_pieces; pi += 1u)
                                    {
                                        if (pieces[pi].def_bb != UINT32_MAX)
                                        {
                                            const uint32_t dbb = pieces[pi].def_bb;
                                            dom_def_next[pi] = dom_def_head[dbb];
                                            dom_def_head[dbb] = pi;
                                        }
                                    }
                                }
                            }

                            // Pass 4: Pure in-place WF_IR_OP_NOP zero-copy rewrite for medium/large functions with no
                            // instruction insertions, or single-pass streaming rewrite with multi-block batch copy.
                            uint64_t* use_flag_bits = NULL;
                            if (ok && has_rewrite_work && (added_homes > 0u || stored_old_home) && prom_load_cnt > 0u)
                            {
                                uint64_t* const home_load_bits = (uint64_t*)wf_opt_ir_arena_zalloc(
                                    scratch, ((size_t)bit_words + 16u) * sizeof(uint64_t), 64u);
                                ok = home_load_bits != NULL;
                                scratch_ok = scratch_ok && ok;
                                if (ok)
                                {
                                    uint32_t min_hl = UINT32_MAX;
                                    uint32_t max_hl = 0u;
                                    uint32_t home_load_cnt = 0u;
                                    for (uint32_t w = 0u; w < bit_words; w += 1u)
                                    {
                                        uint64_t word = special_bits[w];
                                        while (word != 0u)
                                        {
                                            const uint32_t id = (w << 6) + (uint32_t)_tzcnt_u64(word);
                                            word = _blsr_u64(word);
                                            if (id >= old_ni)
                                            {
                                                break;
                                            }
                                            const WfOptInst in = insts[id];
                                            if (in.op == WF_IR_OP_LOAD)
                                            {
                                                const int32_t a = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                if (a >= 0 && objs[a].alive != 0u)
                                                {
                                                    const uint32_t lpi = wf_promo_find_piece(
                                                        pieces, &objs[a], ptr_off[in.op0], wf_ir_type_bytes(in.ty));
                                                    if (lpi != UINT32_MAX &&
                                                        (pieces[lpi].home != UINT32_MAX || stored_old_home))
                                                    {
                                                        wf_promo_bit_set(home_load_bits, id);
                                                        home_load_cnt += 1u;
                                                        if (id < min_hl)
                                                        {
                                                            min_hl = id;
                                                        }
                                                        if (id > max_hl)
                                                        {
                                                            max_hl = id;
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    if (home_load_cnt > 0u)
                                    {
                                        use_flag_bits = (uint64_t*)wf_opt_ir_arena_zalloc(
                                            scratch, ((size_t)bit_words + 16u) * sizeof(uint64_t), 64u);
                                        ok = use_flag_bits != NULL;
                                        scratch_ok = scratch_ok && ok;
                                        if (ok)
                                        {
                                            wf_promo_compute_use_flags_cold(fn, min_hl, max_hl, home_load_bits,
                                                                            use_flag_bits, blocks_seq);
                                        }
                                    }
                                }
                            }
                            if (ok && has_rewrite_work)
                            {
                                const bool can_inplace =
                                    blocks_seq && old_ni > 128u && unpacked_count == 0u && agg_use_count == 0u &&
                                    total_snaps == 0u && !has_ext_expand && !has_2op_cast && !has_fwd_store &&
                                    (dom_def_count == 0u || (added_homes == 0u && !stored_old_home));
                                if (can_inplace)
                                {
                                    uint64_t* const redir_bits = (uint64_t*)wf_opt_ir_arena_zalloc(
                                        scratch, ((size_t)bit_words + 16u) * sizeof(uint64_t), 64u);
                                    uint32_t* const val_map = (uint32_t*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)old_ni * sizeof(uint32_t), 64u);
                                    uint32_t* const cur_val = (uint32_t*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                                    uint32_t* const piece_bb_gen = (uint32_t*)wf_opt_ir_arena_zalloc(
                                        scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                                    const uint32_t out_hw_cap =
                                        added_homes == 0u ? 0u : (fn->home_write_count + est_piece_writes + 16u);
                                    WfOptHomeWrite* out_hw = NULL;
                                    uint32_t* hw_dirty = NULL;
                                    uint32_t* new_hw_off = NULL;
                                    uint32_t* new_hw_cnt = NULL;
                                    const uint8_t* all_htys = fn->home_tys;
                                    const uint32_t total_nh = old_nh + added_homes;
                                    ok = redir_bits != NULL && val_map != NULL && cur_val != NULL &&
                                         piece_bb_gen != NULL;
                                    if (ok && added_homes > 0u)
                                    {
                                        out_hw = (WfOptHomeWrite*)wf_opt_ir_arena_alloc(
                                            scratch, (size_t)out_hw_cap * sizeof(WfOptHomeWrite), 64u);
                                        hw_dirty = (uint32_t*)wf_opt_ir_arena_alloc(
                                            scratch, (size_t)added_homes * sizeof(uint32_t), 64u);
                                        new_hw_off = (uint32_t*)wf_opt_ir_arena_alloc(
                                            scratch, (size_t)old_nb * sizeof(uint32_t), 64u);
                                        new_hw_cnt = (uint32_t*)wf_opt_ir_arena_alloc(
                                            scratch, (size_t)old_nb * sizeof(uint32_t), 64u);
                                        uint8_t* const tmp_htys =
                                            (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)total_nh, 64u);
                                        ok = out_hw != NULL && hw_dirty != NULL && new_hw_off != NULL &&
                                             new_hw_cnt != NULL && tmp_htys != NULL;
                                        if (ok)
                                        {
                                            if (old_nh > 0u)
                                            {
                                                memcpy(tmp_htys, fn->home_tys, (size_t)old_nh);
                                            }
                                            for (uint32_t pi = 0u; pi < total_pieces; pi += 1u)
                                            {
                                                if (pieces[pi].home != UINT32_MAX)
                                                {
                                                    tmp_htys[pieces[pi].home] = pieces[pi].ty;
                                                }
                                            }
                                            all_htys = tmp_htys;
                                        }
                                    }
                                    scratch_ok = scratch_ok && ok;
                                    if (ok)
                                    {
                                        WfOptInst* const w_insts = fn->insts;
                                        WfOptInstAux* const w_aux = fn->aux;
                                        const WfOptInst nop_in = { WF_IR_OP_NOP, WF_IR_TY_VOID, 0u, none, none, none };
                                        const WfOptInstAux zero_ax = { 0u, 0u, 0u };
                                        uint32_t redir_count = 0u;
                                        uint32_t min_r = UINT32_MAX;
                                        uint32_t max_r = 0u;
                                        uint32_t cur_b = 0u;
                                        uint32_t cur_b1 = fn->blocks[0].inst_off + fn->blocks[0].inst_count;
                                        uint32_t hw_dirty_cnt = 0u;
                                        uint32_t hw_cnt = 0u;
                                        bool hw_oom = false;

                                        for (uint32_t w = 0u; w < bit_words && !hw_oom; w += 1u)
                                        {
                                            uint64_t word = special_bits[w];
                                            while (word != 0u && !hw_oom)
                                            {
                                                const uint32_t id = (w << 6) + (uint32_t)_tzcnt_u64(word);
                                                word = _blsr_u64(word);
                                                if (id >= old_ni)
                                                {
                                                    break;
                                                }
                                                while (id >= cur_b1 && cur_b + 1u < old_nb)
                                                {
                                                    if (dom_def_head != NULL && dom_def_head[cur_b] != UINT32_MAX)
                                                    {
                                                        for (uint32_t pi = dom_def_head[cur_b]; pi != UINT32_MAX;
                                                             pi = dom_def_next[pi])
                                                        {
                                                            pieces[pi].def_val = wf_promo_read_piece(
                                                                pieces, cur_val, piece_bb_gen, cur_b + 1u, pi,
                                                                bb0_has_preds);
                                                        }
                                                    }
                                                    if (added_homes > 0u)
                                                    {
                                                        const WfOptBlock pblk = fn->blocks[cur_b];
                                                        new_hw_off[cur_b] = hw_cnt;
                                                        for (uint32_t k = 0u; k < pblk.hw_count && !hw_oom; k += 1u)
                                                        {
                                                            if (hw_cnt < out_hw_cap)
                                                            {
                                                                out_hw[hw_cnt++] = fn->home_writes[pblk.hw_off + k];
                                                            }
                                                            else
                                                            {
                                                                hw_oom = true;
                                                            }
                                                        }
                                                        if (hw_dirty_cnt > 1u)
                                                        {
                                                            for (uint32_t d = 1u; d < hw_dirty_cnt; d += 1u)
                                                            {
                                                                const uint32_t key = hw_dirty[d];
                                                                uint32_t ipos = d;
                                                                while (ipos > 0u && hw_dirty[ipos - 1u] > key)
                                                                {
                                                                    hw_dirty[ipos] = hw_dirty[ipos - 1u];
                                                                    ipos -= 1u;
                                                                }
                                                                hw_dirty[ipos] = key;
                                                            }
                                                        }
                                                        for (uint32_t d = 0u; d < hw_dirty_cnt && !hw_oom; d += 1u)
                                                        {
                                                            const uint32_t pi = hw_dirty[d];
                                                            const uint32_t h = pieces[pi].home;
                                                            const uint32_t hv = cur_val[pi];
                                                            if (hv != none && hv != old_ni + h)
                                                            {
                                                                if (hw_cnt < out_hw_cap)
                                                                {
                                                                    out_hw[hw_cnt++] = (WfOptHomeWrite){
                                                                        .home = h,
                                                                        .val = hv,
                                                                    };
                                                                }
                                                                else
                                                                {
                                                                    hw_oom = true;
                                                                }
                                                            }
                                                        }
                                                        new_hw_cnt[cur_b] = hw_cnt - new_hw_off[cur_b];
                                                        hw_dirty_cnt = 0u;
                                                    }
                                                    cur_b += 1u;
                                                    cur_b1 = fn->blocks[cur_b].inst_off + fn->blocks[cur_b].inst_count;
                                                }
                                                const uint32_t cur_gen = cur_b + 1u;
                                                const WfOptInst in = w_insts[id];
                                                const uint8_t op = in.op;
                                                if (op == WF_IR_OP_ALLOCA)
                                                {
                                                    const int32_t aa = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, id);
                                                    if ((aa >= 0 && objs[aa].alive != 0u && id != late_id) ||
                                                        (all_late_promoted && id == late_id))
                                                    {
                                                        w_insts[id] = nop_in;
                                                        w_aux[id] = zero_ax;
                                                    }
                                                }
                                                else if (op == WF_IR_OP_PTRADD ||
                                                         (op == WF_IR_OP_BITCAST && in.ty == WF_IR_TY_PTR))
                                                {
                                                    const int32_t pa = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, id);
                                                    if (pa >= 0 && objs[pa].alive != 0u)
                                                    {
                                                        w_insts[id] = nop_in;
                                                        w_aux[id] = zero_ax;
                                                    }
                                                }
                                                else if (op == WF_IR_OP_LOAD)
                                                {
                                                    const int32_t la =
                                                        wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                    if (la >= 0 && objs[la].alive != 0u)
                                                    {
                                                        const WfPromoObj* const o = &objs[la];
                                                        const uint32_t pi = wf_promo_find_piece(
                                                            pieces, o, ptr_off[in.op0], wf_ir_type_bytes(in.ty));
                                                        const uint32_t rv =
                                                            pi != UINT32_MAX
                                                                ? wf_promo_read_piece(pieces, cur_val, piece_bb_gen,
                                                                                      cur_gen, pi, bb0_has_preds)
                                                                : none;
                                                        const uint8_t pty = pi != UINT32_MAX ? pieces[pi].ty : in.ty;
                                                        if (rv == none)
                                                        {
                                                            w_insts[id] = (WfOptInst){
                                                                WF_IR_OP_UNDEF, in.ty, 0u, none, none, none,
                                                            };
                                                            w_aux[id] = zero_ax;
                                                        }
                                                        else
                                                        {
                                                            const bool is_ht =
                                                                (rv & BUSTER_WF_PROMO_HOME_TAG) != 0u;
                                                            const uint32_t fv =
                                                                is_ht ? (old_ni + (rv & ~BUSTER_WF_PROMO_HOME_TAG))
                                                                      : rv;
                                                            const bool is_home_val = is_ht || fv >= old_ni;
                                                            if (pty != in.ty)
                                                            {
                                                                const uint8_t cop =
                                                                    (pty == WF_IR_TY_PTR && in.ty == WF_IR_TY_I64)
                                                                        ? (uint8_t)WF_IR_OP_PTRTOINT
                                                                    : (pty == WF_IR_TY_I64 && in.ty == WF_IR_TY_PTR)
                                                                        ? (uint8_t)WF_IR_OP_INTTOPTR
                                                                        : (uint8_t)WF_IR_OP_BITCAST;
                                                                w_insts[id] = (WfOptInst){
                                                                    cop, in.ty, 0u, fv, none, none,
                                                                };
                                                                w_aux[id] = zero_ax;
                                                            }
                                                            else if (is_home_val && use_flag_bits != NULL &&
                                                                     wf_promo_bit_get(use_flag_bits, id))
                                                            {
                                                                w_insts[id] = (WfOptInst){
                                                                    WF_IR_OP_BITCAST, in.ty, 0u, fv, none, none,
                                                                };
                                                                w_aux[id] = zero_ax;
                                                                cur_val[pi] = id;
                                                                if (piece_bb_gen[pi] !=
                                                                    (cur_gen | UINT32_C(0x80000000)))
                                                                {
                                                                    piece_bb_gen[pi] = cur_gen;
                                                                }
                                                            }
                                                            else
                                                            {
                                                                w_insts[id] = nop_in;
                                                                w_aux[id] = zero_ax;
                                                                wf_promo_bit_set(redir_bits, id);
                                                                val_map[id] = fv;
                                                                if (id < min_r)
                                                                {
                                                                    min_r = id;
                                                                }
                                                                if (id > max_r)
                                                                {
                                                                    max_r = id;
                                                                }
                                                                redir_count += 1u;
                                                            }
                                                        }
                                                    }
                                                }
                                                else if (op == WF_IR_OP_STORE)
                                                {
                                                    const int32_t sa =
                                                        wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                    if (sa >= 0 && objs[sa].alive != 0u)
                                                    {
                                                        const WfPromoObj* const o = &objs[sa];
                                                        uint32_t mv = in.op1;
                                                        if (mv < old_ni && wf_promo_bit_get(redir_bits, mv))
                                                        {
                                                            mv = val_map[mv];
                                                        }
                                                        const uint8_t vty =
                                                            mv < old_ni
                                                                ? w_insts[mv].ty
                                                                : (mv < old_ni + total_nh ? all_htys[mv - old_ni]
                                                                                          : (uint8_t)WF_IR_TY_I64);
                                                        const uint32_t pi = wf_promo_find_piece(
                                                            pieces, o, ptr_off[in.op0], wf_ir_type_bytes(vty));
                                                        if (pi != UINT32_MAX)
                                                        {
                                                            const uint8_t pty = pieces[pi].ty;
                                                            if (vty != pty)
                                                            {
                                                                const uint8_t cop =
                                                                    (vty == WF_IR_TY_PTR && pty == WF_IR_TY_I64)
                                                                        ? (uint8_t)WF_IR_OP_PTRTOINT
                                                                    : (vty == WF_IR_TY_I64 && pty == WF_IR_TY_PTR)
                                                                        ? (uint8_t)WF_IR_OP_INTTOPTR
                                                                        : (uint8_t)WF_IR_OP_BITCAST;
                                                                w_insts[id] = (WfOptInst){
                                                                    cop, pty, 0u, mv, none, none,
                                                                };
                                                                w_aux[id] = zero_ax;
                                                                wf_promo_write_piece(pieces, cur_val, piece_bb_gen,
                                                                                     cur_gen, hw_dirty, &hw_dirty_cnt,
                                                                                     pi, id);
                                                            }
                                                            else
                                                            {
                                                                w_insts[id] = nop_in;
                                                                w_aux[id] = zero_ax;
                                                                wf_promo_write_piece(pieces, cur_val, piece_bb_gen,
                                                                                     cur_gen, hw_dirty, &hw_dirty_cnt,
                                                                                     pi, mv);
                                                            }
                                                        }
                                                        else
                                                        {
                                                            w_insts[id] = nop_in;
                                                            w_aux[id] = zero_ax;
                                                        }
                                                    }
                                                }
                                            }
                                        }

                                        // Flush remaining blocks' home_writes when added_homes > 0.
                                        if (added_homes > 0u && !hw_oom)
                                        {
                                            for (uint32_t rb = cur_b; rb < old_nb && !hw_oom; rb += 1u)
                                            {
                                                const WfOptBlock pblk = fn->blocks[rb];
                                                new_hw_off[rb] = hw_cnt;
                                                for (uint32_t k = 0u; k < pblk.hw_count && !hw_oom; k += 1u)
                                                {
                                                    if (hw_cnt < out_hw_cap)
                                                    {
                                                        out_hw[hw_cnt++] = fn->home_writes[pblk.hw_off + k];
                                                    }
                                                    else
                                                    {
                                                        hw_oom = true;
                                                    }
                                                }
                                                if (rb == cur_b && hw_dirty_cnt > 0u)
                                                {
                                                    if (hw_dirty_cnt > 1u)
                                                    {
                                                        for (uint32_t d = 1u; d < hw_dirty_cnt; d += 1u)
                                                        {
                                                            const uint32_t key = hw_dirty[d];
                                                            uint32_t ipos = d;
                                                            while (ipos > 0u && hw_dirty[ipos - 1u] > key)
                                                            {
                                                                hw_dirty[ipos] = hw_dirty[ipos - 1u];
                                                                ipos -= 1u;
                                                            }
                                                            hw_dirty[ipos] = key;
                                                        }
                                                    }
                                                    for (uint32_t d = 0u; d < hw_dirty_cnt && !hw_oom; d += 1u)
                                                    {
                                                        const uint32_t pi = hw_dirty[d];
                                                        const uint32_t h = pieces[pi].home;
                                                        const uint32_t hv = cur_val[pi];
                                                        if (hv != none && hv != old_ni + h)
                                                        {
                                                            if (hw_cnt < out_hw_cap)
                                                            {
                                                                out_hw[hw_cnt++] = (WfOptHomeWrite){
                                                                    .home = h,
                                                                    .val = hv,
                                                                };
                                                            }
                                                            else
                                                            {
                                                                hw_oom = true;
                                                            }
                                                        }
                                                    }
                                                    hw_dirty_cnt = 0u;
                                                }
                                                new_hw_cnt[rb] = hw_cnt - new_hw_off[rb];
                                            }
                                        }

                                        if (!hw_oom)
                                        {
                                            if (redir_count > 0u)
                                            {
                                                wf_promo_remap_insts_sparse_avx512(w_insts, old_ni, NULL, redir_bits,
                                                                                   val_map, min_r, max_r);
                                                if (fn->phi_arg_count > 0u)
                                                {
                                                    wf_promo_remap_u32_sparse_avx512(fn->phi_args, fn->phi_arg_count,
                                                                                     redir_bits, val_map, min_r, max_r);
                                                }
                                                if (fn->call_arg_count > 0u)
                                                {
                                                    wf_promo_remap_u32_sparse_avx512(fn->call_args, fn->call_arg_count,
                                                                                     redir_bits, val_map, min_r, max_r);
                                                }
                                                if (added_homes == 0u && fn->home_write_count > 0u)
                                                {
                                                    wf_promo_remap_hw_sparse_avx512(fn->home_writes,
                                                                                    fn->home_write_count, redir_bits,
                                                                                    val_map, min_r, max_r);
                                                }
                                            }
                                            if (added_homes > 0u)
                                            {
                                                if (redir_count > 0u && hw_cnt > 0u)
                                                {
                                                    wf_promo_remap_hw_sparse_avx512(out_hw, hw_cnt, redir_bits, val_map,
                                                                                    min_r, max_r);
                                                }
                                                const uint32_t new_nh = old_nh + added_homes;
                                                const bool reuse_hw =
                                                    hw_cnt > 0u && hw_cnt <= fn->home_write_cap &&
                                                    fn->home_writes != NULL &&
                                                    fn->home_writes != (WfOptHomeWrite*)wf_opt_empty_tbl;
                                                WfOptHomeWrite* const fin_hw =
                                                    hw_cnt == 0u
                                                        ? (WfOptHomeWrite*)wf_opt_empty_tbl
                                                        : (reuse_hw ? fn->home_writes
                                                                    : (WfOptHomeWrite*)wf_opt_ir_arena_alloc(
                                                                          &mod->arena,
                                                                          (size_t)hw_cnt * sizeof(WfOptHomeWrite),
                                                                          64u));
                                                uint8_t* const fin_htys = (uint8_t*)wf_opt_ir_arena_alloc(
                                                    &mod->arena, (size_t)new_nh, 64u);
                                                if (fin_hw != NULL && fin_htys != NULL)
                                                {
                                                    if (hw_cnt > 0u)
                                                    {
                                                        memcpy(fin_hw, out_hw, (size_t)hw_cnt * sizeof(WfOptHomeWrite));
                                                    }
                                                    if (old_nh > 0u)
                                                    {
                                                        memcpy(fin_htys, fn->home_tys, (size_t)old_nh);
                                                    }
                                                    for (uint32_t pi = 0u; pi < total_pieces; pi += 1u)
                                                    {
                                                        if (pieces[pi].home != UINT32_MAX)
                                                        {
                                                            fin_htys[pieces[pi].home] = pieces[pi].ty;
                                                        }
                                                    }
                                                    fn->home_writes = fin_hw;
                                                    fn->home_write_count = hw_cnt;
                                                    fn->home_write_cap = reuse_hw ? fn->home_write_cap : hw_cnt;
                                                    fn->home_tys = fin_htys;
                                                    fn->home_count = new_nh;
                                                    fn->home_cap = new_nh;
                                                    for (uint32_t b = 0u; b < old_nb; b += 1u)
                                                    {
                                                        fn->blocks[b].hw_off = new_hw_off[b];
                                                        fn->blocks[b].hw_count = new_hw_cnt[b];
                                                    }
                                                    *out_rewrote = true;
                                                }
                                            }
                                            else
                                            {
                                                *out_rewrote = true;
                                            }
                                        }
                                    }
                                }
                                else
                                {
                                const uint32_t synth_budget = (est_piece_writes + est_piece_reads) * 6u +
                                                              agg_use_count * 8u + total_pieces * 4u +
                                                              unpacked_count * 4u + 128u;
                                const uint32_t out_inst_cap = old_ni + synth_budget;
                                const uint32_t out_bit_words = (out_inst_cap + 63u) >> 6;
                                const uint32_t out_hw_cap =
                                    added_homes == 0u ? 0u : (fn->home_write_count + est_piece_writes + 16u);
                                const uint32_t out_cp_cap = fn->const_pool_count + total_pieces * 4u + 4u;
                                const uint32_t sentinel = old_ni + old_nh;

                                const uintptr_t ib_lo = (uintptr_t)mod->insts_buf;
                                const uintptr_t ib_hi = (uintptr_t)(mod->insts_buf + mod->insts_used);
                                const uintptr_t fn_ip = (uintptr_t)fn->insts;
                                const bool in_mod_buf =
                                    mod->insts_buf != NULL && mod->aux_buf != NULL && fn_ip >= ib_lo && fn_ip <= ib_hi;
                                const size_t mod_off = in_mod_buf ? (size_t)(fn->insts - mod->insts_buf) : (size_t)0u;
                                const bool at_mod_tail = in_mod_buf &&
                                                         mod_off + (size_t)old_ni == (size_t)mod->insts_used &&
                                                         fn->aux == mod->aux_buf + mod_off;
                                const size_t stage_off = (mod_off + (size_t)old_ni + 4u + 3u) & ~(size_t)3u;
                                const bool stage_in_mod =
                                    at_mod_tail && stage_off + (size_t)out_inst_cap + 8u <= (size_t)mod->insts_cap;

                                WfPromoOut out;
                                memset(&out, 0, sizeof(out));
                                out.inst_cap = out_inst_cap;
                                out.synth_fix_cap = synth_budget;
                                out.hw_cap = out_hw_cap;
                                out.cp_cap = out_cp_cap;

                                uint32_t* val_map = NULL;
                                uint32_t* cur_val = NULL;
                                uint32_t* piece_bb_gen = NULL;
                                uint32_t* hw_dirty = NULL;
                                uint32_t* snap_vals = NULL;
                                uint32_t* new_bb_off = NULL;
                                uint32_t* new_bb_cnt = NULL;
                                uint32_t* new_hw_off = NULL;
                                uint32_t* new_hw_cnt = NULL;

                                uint32_t stack_vm_fix[64];
                                uint32_t* vm_fixup = stack_vm_fix;
                                const uint32_t vm_fix_cap = est_piece_reads + agg_use_count + 16u;
                                uint32_t vm_fix_cnt = 0u;

                                WfPromoCallPatch stack_cpatches[32];
                                WfPromoCallPatch* call_patches = stack_cpatches;
                                const uint32_t call_patch_cap = agg_use_count > 32u ? agg_use_count : 32u;
                                uint32_t call_patch_cnt = 0u;

                                WfPromoUnpackSlot stack_unpack_slots[32];
                                WfPromoUnpackSlot* unpack_slots = stack_unpack_slots;
                                uint16_t* unpack_slot_map = NULL;
                                uint32_t next_unpack_slot = 0u;

                                if (stage_in_mod)
                                {
                                    out.insts = mod->insts_buf + stage_off;
                                    out.aux = mod->aux_buf + stage_off;
                                }
                                else
                                {
                                    out.insts = (WfOptInst*)wf_opt_ir_arena_alloc(
                                        scratch, ((size_t)out.inst_cap + 4u) * sizeof(WfOptInst), 64u);
                                    out.aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(
                                        scratch, ((size_t)out.inst_cap + 4u) * sizeof(WfOptInstAux), 64u);
                                }
                                out.synth_bits = (uint64_t*)wf_opt_ir_arena_zalloc(
                                    scratch, ((size_t)out_bit_words + 1u) * sizeof(uint64_t), 64u);
                                out.synth_fixup = (uint32_t*)wf_opt_ir_arena_alloc(
                                    scratch, (size_t)out.synth_fix_cap * sizeof(uint32_t), 64u);
                                if (out.hw_cap > 0u)
                                {
                                    out.home_writes = (WfOptHomeWrite*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)out.hw_cap * sizeof(WfOptHomeWrite), 64u);
                                    new_hw_off =
                                        (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)old_nb * sizeof(uint32_t), 64u);
                                    new_hw_cnt =
                                        (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)old_nb * sizeof(uint32_t), 64u);
                                }
                                if (out.cp_cap > 0u)
                                {
                                    out.const_pool = (WfOptConst128*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)out.cp_cap * sizeof(WfOptConst128), 64u);
                                }

                                val_map = (uint32_t*)wf_opt_ir_arena_alloc(
                                    scratch, ((size_t)sentinel + 1u) * sizeof(uint32_t), 64u);
                                cur_val = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                                piece_bb_gen =
                                    (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)p_alloc * sizeof(uint32_t), 64u);
                                new_bb_off = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)old_nb * sizeof(uint32_t), 64u);
                                new_bb_cnt = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)old_nb * sizeof(uint32_t), 64u);

                                ok = out.insts != NULL && out.aux != NULL && out.synth_bits != NULL &&
                                     out.synth_fixup != NULL &&
                                     (out.hw_cap == 0u ||
                                      (out.home_writes != NULL && new_hw_off != NULL && new_hw_cnt != NULL)) &&
                                     (out.cp_cap == 0u || out.const_pool != NULL) && val_map != NULL &&
                                     cur_val != NULL && piece_bb_gen != NULL && new_bb_off != NULL &&
                                     new_bb_cnt != NULL;
                                if (ok && vm_fix_cap > 64u)
                                {
                                    vm_fixup = (uint32_t*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)vm_fix_cap * sizeof(uint32_t), 64u);
                                    ok = vm_fixup != NULL;
                                }
                                if (ok && call_patch_cap > 32u)
                                {
                                    call_patches = (WfPromoCallPatch*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)call_patch_cap * sizeof(WfPromoCallPatch), 64u);
                                    ok = call_patches != NULL;
                                }
                                if (ok && added_homes > 0u)
                                {
                                    hw_dirty = (uint32_t*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)added_homes * sizeof(uint32_t), 64u);
                                    ok = hw_dirty != NULL;
                                }
                                if (ok && total_snaps > 0u)
                                {
                                    snap_vals = (uint32_t*)wf_opt_ir_arena_alloc(
                                        scratch, ((size_t)total_snaps + 1u) * sizeof(uint32_t), 64u);
                                    ok = snap_vals != NULL;
                                }
                                if (ok && unpacked_count > 32u)
                                {
                                    unpack_slots = (WfPromoUnpackSlot*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)unpacked_count * sizeof(WfPromoUnpackSlot), 64u);
                                    ok = unpack_slots != NULL;
                                }
                                if (ok && unpacked_count > 253u)
                                {
                                    unpack_slot_map = (uint16_t*)wf_opt_ir_arena_alloc(
                                        scratch, (size_t)old_ni * sizeof(uint16_t), 64u);
                                    ok = unpack_slot_map != NULL;
                                }
                                scratch_ok = scratch_ok && ok;

                                if (ok)
                                {
                                    if (fn->const_pool_count > 0u)
                                    {
                                        memcpy(out.const_pool, fn->const_pool,
                                               (size_t)fn->const_pool_count * sizeof(WfOptConst128));
                                        out.cp_count = fn->const_pool_count;
                                    }

                                    uint32_t next_spec =
                                        blocks_seq ? wf_promo_next_set_bit(special_bits, 0u, old_ni) : 0u;
                                    uint32_t first_changed = blocks_seq ? UINT32_MAX : 0u;
                                    for (uint32_t b = 0u; b < old_nb && !out.oom; b += 1u)
                                    {
                                        const WfOptBlock blk = fn->blocks[b];
                                        const uint32_t b0 = blk.inst_off;
                                        const uint32_t b1 = b0 + blk.inst_count;
                                        // Batch consecutive untouched blocks into a single bulk copy + ramp.
                                        if (blocks_seq && b1 <= next_spec &&
                                            (dom_def_head == NULL || dom_def_head[b] == UINT32_MAX) &&
                                            (b > 0u || unpacked_count == 0u) &&
                                            (added_homes == 0u || blk.hw_count == 0u))
                                        {
                                            uint32_t b_end = b + 1u;
                                            uint32_t batch_end = b1;
                                            while (b_end < old_nb)
                                            {
                                                const WfOptBlock nbk = fn->blocks[b_end];
                                                const uint32_t nb1 = nbk.inst_off + nbk.inst_count;
                                                if (nb1 > next_spec ||
                                                    (dom_def_head != NULL && dom_def_head[b_end] != UINT32_MAX) ||
                                                    (added_homes > 0u && nbk.hw_count != 0u))
                                                {
                                                    break;
                                                }
                                                batch_end = nb1;
                                                b_end += 1u;
                                            }
                                            const uint32_t run = batch_end - b0;
                                            if (out.inst_count + run <= out.inst_cap)
                                            {
                                                const uint32_t base_out = out.inst_count;
                                                if (base_out != b0 && first_changed == UINT32_MAX)
                                                {
                                                    first_changed = b0;
                                                }
                                                wf_promo_copy_and_ramp(out.insts + base_out, insts + b0,
                                                                       out.aux + base_out, aux + b0, val_map + b0,
                                                                       base_out, run);
                                                out.inst_count = base_out + run;
                                                const uint32_t delta = base_out - b0;
                                                for (uint32_t kb = b; kb < b_end; kb += 1u)
                                                {
                                                    new_bb_off[kb] = fn->blocks[kb].inst_off + delta;
                                                    new_bb_cnt[kb] = fn->blocks[kb].inst_count;
                                                    if (added_homes > 0u)
                                                    {
                                                        new_hw_off[kb] = out.hw_count;
                                                        new_hw_cnt[kb] = 0u;
                                                    }
                                                }
                                            }
                                            else
                                            {
                                                out.oom = true;
                                            }
                                            b = b_end - 1u;
                                            continue;
                                        }

                                        const uint32_t cur_gen = b + 1u;
                                        uint32_t hw_dirty_cnt = 0u;
                                        new_bb_off[b] = out.inst_count;

                                        uint32_t pos = b0;
                                        if (b == 0u && unpacked_count > 0u && fn->param_count > b0 &&
                                            fn->param_count <= b1)
                                        {
                                            const uint32_t pcnt = fn->param_count - b0;
                                            if (out.inst_count + pcnt <= out.inst_cap)
                                            {
                                                wf_promo_copy_and_ramp(out.insts + out.inst_count, insts + b0,
                                                                       out.aux + out.inst_count, aux + b0,
                                                                       val_map + b0, out.inst_count, pcnt);
                                                out.inst_count += pcnt;
                                                pos = fn->param_count;
                                                for (uint32_t p = b0; p < fn->param_count && !out.oom; p += 1u)
                                                {
                                                    if (unpack_ok != NULL && unpack_ok[p] == 255u)
                                                    {
                                                        if (first_changed == UINT32_MAX)
                                                        {
                                                            first_changed = pos;
                                                        }
                                                        const uint32_t slot = next_unpack_slot++;
                                                        if (unpack_slot_map != NULL)
                                                        {
                                                            unpack_ok[p] = 254u;
                                                            unpack_slot_map[p] = (uint16_t)slot;
                                                        }
                                                        else
                                                        {
                                                            unpack_ok[p] = (uint8_t)(2u + slot);
                                                        }
                                                        const uint8_t pcls =
                                                            (uint8_t)(aux[p].meta >> BUSTER_WF_IR_ABI_SHIFT);
                                                        const uint32_t psz = wf_ir_aux_hi(aux[p].imm_u64);
                                                        WfPromoUnpackSlot* const us = &unpack_slots[slot];
                                                        us->v0 = none;
                                                        us->v1 = none;
                                                        us->t0 = 0u;
                                                        us->t1 = 0u;
                                                        if (wf_ir_abi_part(pcls, 0u) != 0u)
                                                        {
                                                            const uint8_t t0 = wf_promo_abi_part_ty(pcls, 0u, psz);
                                                            us->t0 = t0;
                                                            us->v0 = wf_promo_emit(&out, WF_IR_OP_AGG_GET, t0, 0u,
                                                                                   val_map[p], none, none,
                                                                                   wf_ir_aux_pack(0u, 0u), 0u, 0u);
                                                        }
                                                        if (wf_ir_abi_part(pcls, 1u) != 0u)
                                                        {
                                                            const uint8_t t1 = wf_promo_abi_part_ty(pcls, 1u, psz);
                                                            us->t1 = t1;
                                                            us->v1 = wf_promo_emit(&out, WF_IR_OP_AGG_GET, t1, 0u,
                                                                                   val_map[p], none, none,
                                                                                   wf_ir_aux_pack(8u, 0u), 0u, 0u);
                                                        }
                                                    }
                                                }
                                            }
                                            else
                                            {
                                                out.oom = true;
                                            }
                                        }

                                        const bool has_blk_dom =
                                            dom_def_head != NULL && dom_def_head[b] != UINT32_MAX && b1 > pos;
                                        const uint32_t seg_cnt = has_blk_dom ? 2u : 1u;
                                        for (uint32_t seg = 0u; seg < seg_cnt && !out.oom; seg += 1u)
                                        {
                                            if (seg == 1u)
                                            {
                                                // Right before block b's terminator, freeze single-def-block dominating pieces.
                                                for (uint32_t pi = dom_def_head[b]; pi != UINT32_MAX && !out.oom;
                                                     pi = dom_def_next[pi])
                                                {
                                                    uint32_t v = wf_promo_read_piece(pieces, cur_val, piece_bb_gen,
                                                                                     cur_gen, pi, bb0_has_preds);
                                                    if (v == none)
                                                    {
                                                        v = wf_promo_emit_undef(&out, pieces[pi].ty);
                                                    }
                                                    else if ((v & BUSTER_WF_PROMO_TAG_MASK) != 0u)
                                                    {
                                                        v = wf_promo_emit(&out, WF_IR_OP_BITCAST, pieces[pi].ty, 0u, v,
                                                                          none, none, 0u, 0u, 0u);
                                                    }
                                                    pieces[pi].def_val = v;
                                                }
                                            }
                                            const uint32_t seg_end = (has_blk_dom && seg == 0u) ? (b1 - 1u) : b1;
                                            while (pos < seg_end && !out.oom)
                                            {
                                                uint32_t nxt = seg_end;
                                                if (blocks_seq)
                                                {
                                                    if (next_spec < pos)
                                                    {
                                                        next_spec = wf_promo_next_set_bit(special_bits, pos, old_ni);
                                                    }
                                                    if (next_spec < seg_end)
                                                    {
                                                        nxt = next_spec;
                                                    }
                                                }
                                                else
                                                {
                                                    nxt = wf_promo_next_set_bit(special_bits, pos, seg_end);
                                                }
                                                if (nxt > pos)
                                                {
                                                    const uint32_t run = nxt - pos;
                                                    if (out.inst_count + run <= out.inst_cap)
                                                    {
                                                        if (out.inst_count != pos && first_changed == UINT32_MAX)
                                                        {
                                                            first_changed = pos;
                                                        }
                                                        wf_promo_copy_and_ramp(out.insts + out.inst_count, insts + pos,
                                                                               out.aux + out.inst_count, aux + pos,
                                                                               val_map + pos, out.inst_count, run);
                                                        out.inst_count += run;
                                                    }
                                                    else
                                                    {
                                                        out.oom = true;
                                                    }
                                                    pos = nxt;
                                                }
                                                if (pos >= seg_end || out.oom)
                                                {
                                                    break;
                                                }
                                                const uint32_t i = pos;
                                                pos += 1u;
                                                const uint32_t map_lim = blocks_seq ? i : 0u;
                                                const WfOptInst in = insts[i];
                                                const WfOptInstAux ax = aux[i];
                                                const uint8_t op = in.op;
                                                bool handled = false;

                                                switch (op)
                                                {
                                                    case WF_IR_OP_ALLOCA:
                                                    {
                                                        const int32_t aa = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, i);
                                                        if ((aa >= 0 && objs[aa].alive != 0u && i != late_id) ||
                                                            (all_late_promoted && i == late_id))
                                                        {
                                                            handled = true;
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_PTRADD:
                                                    {
                                                        const int32_t pa = wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, i);
                                                        if (pa >= 0 && objs[pa].alive != 0u)
                                                        {
                                                            handled = true;
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_BITCAST:
                                                    {
                                                        if (in.ty == WF_IR_TY_PTR)
                                                        {
                                                            const int32_t pa =
                                                                wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, i);
                                                            if (pa >= 0 && objs[pa].alive != 0u)
                                                            {
                                                                handled = true;
                                                            }
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_LOAD:
                                                    {
                                                        const int32_t la =
                                                            wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                        if (la >= 0 && objs[la].alive != 0u)
                                                        {
                                                            const WfPromoObj* const o = &objs[la];
                                                            const uint32_t pi = wf_promo_find_piece(
                                                                pieces, o, ptr_off[in.op0], wf_ir_type_bytes(in.ty));
                                                            uint32_t v = pi != UINT32_MAX
                                                                             ? wf_promo_read_piece(pieces, cur_val,
                                                                                                   piece_bb_gen,
                                                                                                   cur_gen, pi,
                                                                                                   bb0_has_preds)
                                                                             : none;
                                                            const uint8_t pty = pi != UINT32_MAX ? pieces[pi].ty : in.ty;
                                                            if (v == none)
                                                            {
                                                                v = wf_promo_emit_undef(&out, pty);
                                                            }
                                                            else if ((v & BUSTER_WF_PROMO_TAG_MASK) != 0u &&
                                                                     use_flag_bits != NULL &&
                                                                     wf_promo_bit_get(use_flag_bits, i))
                                                            {
                                                                v = wf_promo_emit(&out, WF_IR_OP_BITCAST, pty, 0u, v,
                                                                                  none, none, 0u, 0u, 0u);
                                                                cur_val[pi] = v;
                                                                if (piece_bb_gen[pi] !=
                                                                    (cur_gen | UINT32_C(0x80000000)))
                                                                {
                                                                    piece_bb_gen[pi] = cur_gen;
                                                                }
                                                            }
                                                            const uint32_t rv = wf_promo_cast(&out, v, pty, in.ty);
                                                            val_map[i] = rv;
                                                            if (rv != none && (rv & BUSTER_WF_PROMO_TAG_MASK) != 0u)
                                                            {
                                                                if (vm_fix_cnt < vm_fix_cap)
                                                                {
                                                                    vm_fixup[vm_fix_cnt++] = i;
                                                                }
                                                                else
                                                                {
                                                                    out.oom = true;
                                                                }
                                                            }
                                                            handled = true;
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_STORE:
                                                    {
                                                        const int32_t sa =
                                                            wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                        if (sa >= 0 && objs[sa].alive != 0u)
                                                        {
                                                            const WfPromoObj* const o = &objs[sa];
                                                            const uint8_t vty = wf_promo_val_ty(fn, in.op1);
                                                            const uint32_t pi = wf_promo_find_piece(
                                                                pieces, o, ptr_off[in.op0], wf_ir_type_bytes(vty));
                                                            if (pi != UINT32_MAX)
                                                            {
                                                                const uint32_t mv =
                                                                    wf_promo_map_op(val_map, old_ni, map_lim, in.op1);
                                                                const uint32_t cv =
                                                                    wf_promo_cast(&out, mv, vty, pieces[pi].ty);
                                                                wf_promo_write_piece(pieces, cur_val, piece_bb_gen,
                                                                                     cur_gen, hw_dirty, &hw_dirty_cnt,
                                                                                     pi, cv);
                                                            }
                                                            handled = true;
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_AGG_LOAD:
                                                    {
                                                        const int32_t slot =
                                                            wf_promo_get_agg_slot(agg_src_bits, agg_src_idx, old_ni, i);
                                                        if (slot >= 0)
                                                        {
                                                            const WfPromoAggSlot as = agg_slots[slot];
                                                            const int32_t ala = (int32_t)as.obj;
                                                            if (objs[ala].alive != 0u)
                                                            {
                                                                const WfPromoObj* const o = &objs[ala];
                                                                const uint32_t soff = as.snap_off;
                                                                for (uint32_t k = 0u;
                                                                     k < (uint32_t)o->piece_count && !out.oom; k += 1u)
                                                                {
                                                                    const uint32_t pi = o->piece_first + k;
                                                                    uint32_t v = wf_promo_read_piece(
                                                                        pieces, cur_val, piece_bb_gen, cur_gen, pi,
                                                                        bb0_has_preds);
                                                                    if (v != none &&
                                                                        (v & BUSTER_WF_PROMO_TAG_MASK) != 0u)
                                                                    {
                                                                        v = wf_promo_emit(&out, WF_IR_OP_BITCAST,
                                                                                          pieces[pi].ty, 0u, v, none,
                                                                                          none, 0u, 0u, 0u);
                                                                        cur_val[pi] = v;
                                                                        if (piece_bb_gen[pi] !=
                                                                            (cur_gen | UINT32_C(0x80000000)))
                                                                        {
                                                                            piece_bb_gen[pi] = cur_gen;
                                                                        }
                                                                    }
                                                                    snap_vals[soff + k] = v;
                                                                }
                                                                handled = true;
                                                            }
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_AGG_STORE:
                                                    {
                                                        const uint32_t sz = wf_ir_aux_lo(ax.imm_u64);
                                                        const int32_t dst_aid =
                                                            wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                        const int32_t src_slot = wf_promo_get_agg_slot(
                                                            agg_src_bits, agg_src_idx, old_ni, in.op1);
                                                        const int32_t src_aid =
                                                            src_slot >= 0 ? (int32_t)agg_slots[src_slot].obj : -1;
                                                        const bool dst_pro = dst_aid >= 0 && objs[dst_aid].alive != 0u;
                                                        const bool src_pro = src_aid >= 0 && objs[src_aid].alive != 0u;
                                                        const int32_t uslot = wf_promo_get_unpack_slot(
                                                            unpack_ok, unpack_slot_map, old_ni, in.op1);
                                                        if (dst_pro)
                                                        {
                                                            const WfPromoObj* const do_ = &objs[dst_aid];
                                                            const uint32_t doff = ptr_off[in.op0];
                                                            if (src_pro)
                                                            {
                                                                const WfPromoObj* const so = &objs[src_aid];
                                                                const WfPromoAggSlot as = agg_slots[src_slot];
                                                                const uint32_t soff = as.off;
                                                                const uint32_t sbase = as.snap_off;
                                                                for (uint32_t k = 0u; k < (uint32_t)so->piece_count;
                                                                     k += 1u)
                                                                {
                                                                    const WfPromoPiece sp = pieces[so->piece_first + k];
                                                                    if ((uint32_t)sp.off >= soff &&
                                                                        (uint32_t)sp.off + (uint32_t)sp.size <=
                                                                            soff + sz)
                                                                    {
                                                                        const uint32_t dpi = wf_promo_find_piece(
                                                                            pieces, do_, doff + ((uint32_t)sp.off - soff),
                                                                            sp.size);
                                                                        if (dpi != UINT32_MAX)
                                                                        {
                                                                            const uint32_t sv = snap_vals[sbase + k];
                                                                            const uint32_t dv =
                                                                                sv == none
                                                                                    ? wf_promo_emit_undef(
                                                                                          &out, pieces[dpi].ty)
                                                                                    : wf_promo_cast(&out, sv, sp.ty,
                                                                                                    pieces[dpi].ty);
                                                                            wf_promo_write_piece(
                                                                                pieces, cur_val, piece_bb_gen, cur_gen,
                                                                                hw_dirty, &hw_dirty_cnt, dpi, dv);
                                                                        }
                                                                    }
                                                                }
                                                            }
                                                            else if (uslot >= 0)
                                                            {
                                                                const WfPromoUnpackSlot us = unpack_slots[uslot];
                                                                if (us.v0 != none)
                                                                {
                                                                    const uint32_t lim0 =
                                                                        wf_ir_type_bytes(us.t0) > 8u
                                                                            ? wf_ir_type_bytes(us.t0)
                                                                            : (sz < 8u ? sz : 8u);
                                                                    wf_promo_unpack_part(
                                                                        &out, us.v0, us.t0, 0u, lim0, pieces,
                                                                        do_->piece_first, do_->piece_count, doff,
                                                                        cur_val, piece_bb_gen, cur_gen, hw_dirty,
                                                                        &hw_dirty_cnt);
                                                                }
                                                                else
                                                                {
                                                                    // PAD_INT / PAD_SSE: bytes [0, 8) are undef.
                                                                    for (uint32_t k = 0u;
                                                                         k < (uint32_t)do_->piece_count; k += 1u)
                                                                    {
                                                                        const uint32_t pi = do_->piece_first + k;
                                                                        if ((uint32_t)pieces[pi].off >= doff &&
                                                                            (uint32_t)pieces[pi].off < doff + 8u)
                                                                        {
                                                                            const uint32_t uv = wf_promo_emit_undef(
                                                                                &out, pieces[pi].ty);
                                                                            wf_promo_write_piece(
                                                                                pieces, cur_val, piece_bb_gen, cur_gen,
                                                                                hw_dirty, &hw_dirty_cnt, pi, uv);
                                                                        }
                                                                    }
                                                                }
                                                                if (us.v1 != none)
                                                                {
                                                                    wf_promo_unpack_part(
                                                                        &out, us.v1, us.t1, 8u, sz, pieces,
                                                                        do_->piece_first, do_->piece_count, doff,
                                                                        cur_val, piece_bb_gen, cur_gen, hw_dirty,
                                                                        &hw_dirty_cnt);
                                                                }
                                                                else if (us.v0 != none &&
                                                                         wf_ir_type_bytes(us.t0) <= 8u && sz > 8u)
                                                                {
                                                                    for (uint32_t k = 0u;
                                                                         k < (uint32_t)do_->piece_count; k += 1u)
                                                                    {
                                                                        const uint32_t pi = do_->piece_first + k;
                                                                        if ((uint32_t)pieces[pi].off >= doff + 8u &&
                                                                            (uint32_t)pieces[pi].off < doff + sz)
                                                                        {
                                                                            const uint32_t uv = wf_promo_emit_undef(
                                                                                &out, pieces[pi].ty);
                                                                            wf_promo_write_piece(
                                                                                pieces, cur_val, piece_bb_gen, cur_gen,
                                                                                hw_dirty, &hw_dirty_cnt, pi, uv);
                                                                        }
                                                                    }
                                                                }
                                                            }
                                                            else if (in.op1 < old_ni &&
                                                                     (insts[in.op1].op == WF_IR_OP_AGG_MAKE ||
                                                                      insts[in.op1].op == WF_IR_OP_AGG_MAKE2))
                                                            {
                                                                const WfOptInst min = insts[in.op1];
                                                                const uint32_t off0 =
                                                                    min.op == WF_IR_OP_AGG_MAKE
                                                                        ? wf_ir_aux_hi(aux[in.op1].imm_u64)
                                                                        : 0u;
                                                                const uint8_t t0 = wf_promo_val_ty(fn, min.op0);
                                                                const uint32_t m0 =
                                                                    wf_promo_map_op(val_map, old_ni, map_lim, min.op0);
                                                                const uint32_t lim0 =
                                                                    min.op == WF_IR_OP_AGG_MAKE2
                                                                        ? 8u
                                                                        : (off0 + wf_ir_type_bytes(t0) <= sz
                                                                               ? off0 + wf_ir_type_bytes(t0)
                                                                               : sz);
                                                                if (off0 != 0u)
                                                                {
                                                                    for (uint32_t k = 0u;
                                                                         k < (uint32_t)do_->piece_count; k += 1u)
                                                                    {
                                                                        const uint32_t pi = do_->piece_first + k;
                                                                        if ((uint32_t)pieces[pi].off >= doff &&
                                                                            (uint32_t)pieces[pi].off < doff + off0)
                                                                        {
                                                                            const uint32_t uv = wf_promo_emit_undef(
                                                                                &out, pieces[pi].ty);
                                                                            wf_promo_write_piece(
                                                                                pieces, cur_val, piece_bb_gen, cur_gen,
                                                                                hw_dirty, &hw_dirty_cnt, pi, uv);
                                                                        }
                                                                    }
                                                                }
                                                                wf_promo_unpack_part(&out, m0, t0, off0, lim0, pieces,
                                                                                     do_->piece_first, do_->piece_count,
                                                                                     doff, cur_val, piece_bb_gen,
                                                                                     cur_gen, hw_dirty, &hw_dirty_cnt);
                                                                if (min.op == WF_IR_OP_AGG_MAKE2)
                                                                {
                                                                    const uint8_t t1 = wf_promo_val_ty(fn, min.op1);
                                                                    const uint32_t m1 = wf_promo_map_op(
                                                                        val_map, old_ni, map_lim, min.op1);
                                                                    wf_promo_unpack_part(
                                                                        &out, m1, t1, 8u, sz, pieces, do_->piece_first,
                                                                        do_->piece_count, doff, cur_val, piece_bb_gen,
                                                                        cur_gen, hw_dirty, &hw_dirty_cnt);
                                                                }
                                                            }
                                                            else if (in.op1 < old_ni &&
                                                                     insts[in.op1].op == WF_IR_OP_UNDEF)
                                                            {
                                                                for (uint32_t k = 0u; k < (uint32_t)do_->piece_count;
                                                                     k += 1u)
                                                                {
                                                                    const uint32_t pi = do_->piece_first + k;
                                                                    const WfPromoPiece p = pieces[pi];
                                                                    if ((uint32_t)p.off >= doff &&
                                                                        (uint32_t)p.off + (uint32_t)p.size <= doff + sz)
                                                                    {
                                                                        const uint32_t uv =
                                                                            wf_promo_emit_undef(&out, p.ty);
                                                                        wf_promo_write_piece(
                                                                            pieces, cur_val, piece_bb_gen, cur_gen,
                                                                            hw_dirty, &hw_dirty_cnt, pi, uv);
                                                                    }
                                                                }
                                                            }
                                                            else
                                                            {
                                                                // External agg value (MEM-class param, VA_ARG, non-unpacked call, external agg.load).
                                                                const uint32_t msrc =
                                                                    wf_promo_map_op(val_map, old_ni, map_lim, in.op1);
                                                                for (uint32_t k = 0u;
                                                                     k < (uint32_t)do_->piece_count && !out.oom;
                                                                     k += 1u)
                                                                {
                                                                    const uint32_t pi = do_->piece_first + k;
                                                                    const WfPromoPiece p = pieces[pi];
                                                                    if ((uint32_t)p.off >= doff &&
                                                                        (uint32_t)p.off + (uint32_t)p.size <= doff + sz)
                                                                    {
                                                                        const uint32_t rel = (uint32_t)p.off - doff;
                                                                        const uint32_t gv = wf_promo_emit(
                                                                            &out, WF_IR_OP_AGG_GET, p.ty, 0u, msrc,
                                                                            none, none, wf_ir_aux_pack(rel, 0u), 0u, 0u);
                                                                        wf_promo_write_piece(
                                                                            pieces, cur_val, piece_bb_gen, cur_gen,
                                                                            hw_dirty, &hw_dirty_cnt, pi, gv);
                                                                    }
                                                                }
                                                            }
                                                            handled = true;
                                                        }
                                                        else if (src_pro)
                                                        {
                                                            // Store promoted AGG_LOAD snapshot directly to external destination pointer.
                                                            const WfPromoObj* const so = &objs[src_aid];
                                                            const WfPromoAggSlot as = agg_slots[src_slot];
                                                            const uint32_t soff = as.off;
                                                            const uint32_t sbase = as.snap_off;
                                                            const uint32_t mdst =
                                                                wf_promo_map_op(val_map, old_ni, map_lim, in.op0);
                                                            for (uint32_t k = 0u;
                                                                 k < (uint32_t)so->piece_count && !out.oom; k += 1u)
                                                            {
                                                                const WfPromoPiece sp = pieces[so->piece_first + k];
                                                                if ((uint32_t)sp.off >= soff &&
                                                                    (uint32_t)sp.off + (uint32_t)sp.size <= soff + sz)
                                                                {
                                                                    const uint32_t rel = (uint32_t)sp.off - soff;
                                                                    const uint32_t addr =
                                                                        wf_promo_emit_ptr_off(&out, mdst, rel);
                                                                    const uint32_t sv =
                                                                        snap_vals[sbase + k] == none
                                                                            ? wf_promo_emit_undef(&out, sp.ty)
                                                                            : snap_vals[sbase + k];
                                                                    (void)wf_promo_emit(&out, WF_IR_OP_STORE,
                                                                                        WF_IR_TY_VOID, 0u, addr, sv,
                                                                                        none, 0u, ax.alias_id,
                                                                                        wf_ir_meta_pack(1u, 0u));
                                                                }
                                                            }
                                                            handled = true;
                                                        }
                                                        else if (uslot >= 0)
                                                        {
                                                            // Store unpacked register-ABI PARAM/CALL directly to external pointer without frame round-trip.
                                                            const WfPromoUnpackSlot us = unpack_slots[uslot];
                                                            const uint32_t mdst =
                                                                wf_promo_map_op(val_map, old_ni, map_lim, in.op0);
                                                            const uint16_t raw_al = wf_ir_meta_lo(ax.meta);
                                                            const uint16_t al0 = raw_al == 0u ? 1u : raw_al;
                                                            const uint16_t al1 = al0 >= 8u ? 8u : al0;
                                                            if (us.v0 != none)
                                                            {
                                                                (void)wf_promo_emit(&out, WF_IR_OP_STORE, WF_IR_TY_VOID,
                                                                                    0u, mdst, us.v0, none, 0u,
                                                                                    ax.alias_id,
                                                                                    wf_ir_meta_pack(al0, 0u));
                                                            }
                                                            if (us.v1 != none && !out.oom)
                                                            {
                                                                const uint32_t p1 = wf_promo_emit_ptr_off(&out, mdst, 8u);
                                                                (void)wf_promo_emit(&out, WF_IR_OP_STORE, WF_IR_TY_VOID,
                                                                                    0u, p1, us.v1, none, 0u, ax.alias_id,
                                                                                    wf_ir_meta_pack(al1, 0u));
                                                            }
                                                            handled = true;
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_AGG_GET:
                                                    {
                                                        if (in.op0 < old_ni)
                                                        {
                                                            const uint32_t goff = wf_ir_aux_lo(ax.imm_u64);
                                                            const uint32_t nb = wf_ir_type_bytes(in.ty);
                                                            const int32_t slot = wf_promo_get_agg_slot(
                                                                agg_src_bits, agg_src_idx, old_ni, in.op0);
                                                            const int32_t uslot = wf_promo_get_unpack_slot(
                                                                unpack_ok, unpack_slot_map, old_ni, in.op0);
                                                            if (slot >= 0 && objs[agg_slots[slot].obj].alive != 0u)
                                                            {
                                                                const WfPromoAggSlot as = agg_slots[slot];
                                                                const WfPromoObj* const so = &objs[as.obj];
                                                                const uint32_t lim =
                                                                    goff + nb <= (uint32_t)as.sz ? goff + nb : (uint32_t)as.sz;
                                                                const uint32_t rv = wf_promo_pack_part(
                                                                    &out, in.ty, goff, lim, pieces, so->piece_first,
                                                                    so->piece_count, as.off, snap_vals + as.snap_off);
                                                                val_map[i] = rv;
                                                                if (rv != none && (rv & BUSTER_WF_PROMO_TAG_MASK) != 0u)
                                                                {
                                                                    if (vm_fix_cnt < vm_fix_cap)
                                                                    {
                                                                        vm_fixup[vm_fix_cnt++] = i;
                                                                    }
                                                                    else
                                                                    {
                                                                        out.oom = true;
                                                                    }
                                                                }
                                                                handled = true;
                                                            }
                                                            else if (uslot >= 0)
                                                            {
                                                                const WfPromoUnpackSlot us = unpack_slots[uslot];
                                                                const uint32_t pv = goff == 0u ? us.v0 : us.v1;
                                                                const uint8_t pty = goff == 0u ? us.t0 : us.t1;
                                                                if (pv != none)
                                                                {
                                                                    uint32_t rv = none;
                                                                    if (wf_ir_type_bytes(pty) == nb &&
                                                                        in.ty != WF_IR_TY_I1)
                                                                    {
                                                                        rv = wf_promo_cast(&out, pv, pty, in.ty);
                                                                    }
                                                                    else
                                                                    {
                                                                        const uint8_t bty = wf_promo_int_ty_for_bytes(
                                                                            wf_ir_type_bytes(pty));
                                                                        const uint32_t bv =
                                                                            wf_promo_cast(&out, pv, pty, bty);
                                                                        const uint8_t nty =
                                                                            in.ty == WF_IR_TY_I1
                                                                                ? (uint8_t)WF_IR_TY_I1
                                                                                : wf_promo_int_ty_for_bytes(nb);
                                                                        const uint32_t nv = wf_promo_emit(
                                                                            &out, WF_IR_OP_TRUNC, nty, 0u, bv, none,
                                                                            none, 0u, 0u, 0u);
                                                                        rv = in.ty == WF_IR_TY_I1
                                                                                 ? nv
                                                                                 : wf_promo_cast(&out, nv, nty, in.ty);
                                                                    }
                                                                    val_map[i] = rv;
                                                                    if (rv != none &&
                                                                        (rv & BUSTER_WF_PROMO_TAG_MASK) != 0u)
                                                                    {
                                                                        if (vm_fix_cnt < vm_fix_cap)
                                                                        {
                                                                            vm_fixup[vm_fix_cnt++] = i;
                                                                        }
                                                                        else
                                                                        {
                                                                            out.oom = true;
                                                                        }
                                                                    }
                                                                    handled = true;
                                                                }
                                                            }
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_MEMCPY:
                                                    case WF_IR_OP_MEMMOVE:
                                                    {
                                                        const int32_t da =
                                                            wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                        const int32_t sa =
                                                            wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op1);
                                                        const bool dst_pro = da >= 0 && objs[da].alive != 0u;
                                                        const bool src_pro = sa >= 0 && objs[sa].alive != 0u;
                                                        if (dst_pro || src_pro)
                                                        {
                                                            const uint32_t len = (uint32_t)aux[in.op2].imm_u64;
                                                            if (len > 0u)
                                                            {
                                                                if (dst_pro && src_pro)
                                                                {
                                                                    // Snapshot all source pieces first so overlapping memmove (da == sa) is exact.
                                                                    const WfPromoObj* const so = &objs[sa];
                                                                    const WfPromoObj* const do_ = &objs[da];
                                                                    const uint32_t soff = ptr_off[in.op1];
                                                                    const uint32_t doff = ptr_off[in.op0];
                                                                    uint32_t tmp_v[BUSTER_WF_PROMO_MAX_PIECES];
                                                                    uint32_t tmp_dst[BUSTER_WF_PROMO_MAX_PIECES];
                                                                    uint8_t tmp_sty[BUSTER_WF_PROMO_MAX_PIECES];
                                                                    uint32_t tn = 0u;
                                                                    for (uint32_t k = 0u;
                                                                         k < (uint32_t)so->piece_count; k += 1u)
                                                                    {
                                                                        const uint32_t spi = so->piece_first + k;
                                                                        const WfPromoPiece sp = pieces[spi];
                                                                        if ((uint32_t)sp.off >= soff &&
                                                                            (uint32_t)sp.off + (uint32_t)sp.size <=
                                                                                soff + len)
                                                                        {
                                                                            const uint32_t dpi = wf_promo_find_piece(
                                                                                pieces, do_,
                                                                                doff + ((uint32_t)sp.off - soff),
                                                                                sp.size);
                                                                            if (dpi != UINT32_MAX &&
                                                                                tn < BUSTER_WF_PROMO_MAX_PIECES)
                                                                            {
                                                                                tmp_v[tn] = wf_promo_read_piece(
                                                                                    pieces, cur_val, piece_bb_gen,
                                                                                    cur_gen, spi, bb0_has_preds);
                                                                                tmp_dst[tn] = dpi;
                                                                                tmp_sty[tn] = sp.ty;
                                                                                tn += 1u;
                                                                            }
                                                                        }
                                                                    }
                                                                    for (uint32_t t = 0u; t < tn && !out.oom; t += 1u)
                                                                    {
                                                                        const uint32_t dpi = tmp_dst[t];
                                                                        const uint32_t dv =
                                                                            tmp_v[t] == none
                                                                                ? wf_promo_emit_undef(&out,
                                                                                                      pieces[dpi].ty)
                                                                                : wf_promo_cast(&out, tmp_v[t],
                                                                                                tmp_sty[t],
                                                                                                pieces[dpi].ty);
                                                                        wf_promo_write_piece(
                                                                            pieces, cur_val, piece_bb_gen, cur_gen,
                                                                            hw_dirty, &hw_dirty_cnt, dpi, dv);
                                                                    }
                                                                }
                                                                else if (dst_pro)
                                                                {
                                                                    const WfPromoObj* const do_ = &objs[da];
                                                                    const uint32_t doff = ptr_off[in.op0];
                                                                    const uint32_t msrc = wf_promo_map_op(
                                                                        val_map, old_ni, map_lim, in.op1);
                                                                    for (uint32_t k = 0u;
                                                                         k < (uint32_t)do_->piece_count && !out.oom;
                                                                         k += 1u)
                                                                    {
                                                                        const uint32_t pi = do_->piece_first + k;
                                                                        const WfPromoPiece p = pieces[pi];
                                                                        if ((uint32_t)p.off >= doff &&
                                                                            (uint32_t)p.off + (uint32_t)p.size <=
                                                                                doff + len)
                                                                        {
                                                                            const uint32_t addr = wf_promo_emit_ptr_off(
                                                                                &out, msrc, (uint32_t)p.off - doff);
                                                                            const uint32_t lv = wf_promo_emit(
                                                                                &out, WF_IR_OP_LOAD, p.ty, 0u, addr,
                                                                                none, none, 0u, ax.alias_id,
                                                                                wf_ir_meta_pack(1u, 0u));
                                                                            wf_promo_write_piece(
                                                                                pieces, cur_val, piece_bb_gen, cur_gen,
                                                                                hw_dirty, &hw_dirty_cnt, pi, lv);
                                                                        }
                                                                    }
                                                                }
                                                                else
                                                                {
                                                                    const WfPromoObj* const so = &objs[sa];
                                                                    const uint32_t soff = ptr_off[in.op1];
                                                                    const uint32_t mdst = wf_promo_map_op(
                                                                        val_map, old_ni, map_lim, in.op0);
                                                                    for (uint32_t k = 0u;
                                                                         k < (uint32_t)so->piece_count && !out.oom;
                                                                         k += 1u)
                                                                    {
                                                                        const uint32_t pi = so->piece_first + k;
                                                                        const WfPromoPiece p = pieces[pi];
                                                                        if ((uint32_t)p.off >= soff &&
                                                                            (uint32_t)p.off + (uint32_t)p.size <=
                                                                                soff + len)
                                                                        {
                                                                            const uint32_t addr = wf_promo_emit_ptr_off(
                                                                                &out, mdst, (uint32_t)p.off - soff);
                                                                            const uint32_t rv = wf_promo_read_piece(
                                                                                pieces, cur_val, piece_bb_gen, cur_gen,
                                                                                pi, bb0_has_preds);
                                                                            const uint32_t sv =
                                                                                rv == none
                                                                                    ? wf_promo_emit_undef(&out, p.ty)
                                                                                    : rv;
                                                                            (void)wf_promo_emit(
                                                                                &out, WF_IR_OP_STORE, WF_IR_TY_VOID, 0u,
                                                                                addr, sv, none, 0u, ax.alias_id,
                                                                                wf_ir_meta_pack(1u, 0u));
                                                                        }
                                                                    }
                                                                }
                                                            }
                                                            handled = true;
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_MEMSET:
                                                    {
                                                        const int32_t msa =
                                                            wf_promo_get_ptr(ptr_bits, ptr_obj, old_ni, in.op0);
                                                        if (msa >= 0 && objs[msa].alive != 0u)
                                                        {
                                                            const WfPromoObj* const do_ = &objs[msa];
                                                            const uint32_t doff = ptr_off[in.op0];
                                                            const uint32_t len = (uint32_t)aux[in.op2].imm_u64;
                                                            const uint8_t fb = (uint8_t)(aux[in.op1].imm_u64 & 0xFFu);
                                                            for (uint32_t k = 0u;
                                                                 k < (uint32_t)do_->piece_count && !out.oom; k += 1u)
                                                            {
                                                                const uint32_t pi = do_->piece_first + k;
                                                                const WfPromoPiece p = pieces[pi];
                                                                if ((uint32_t)p.off >= doff &&
                                                                    (uint32_t)p.off + (uint32_t)p.size <= doff + len)
                                                                {
                                                                    const uint32_t mv =
                                                                        wf_promo_emit_memset_val(&out, p.ty, fb);
                                                                    wf_promo_write_piece(pieces, cur_val, piece_bb_gen,
                                                                                         cur_gen, hw_dirty,
                                                                                         &hw_dirty_cnt, pi, mv);
                                                                }
                                                            }
                                                            handled = true;
                                                        }
                                                        break;
                                                    }
                                                    case WF_IR_OP_CALL:
                                                    case WF_IR_OP_CALL_IND:
                                                    case WF_IR_OP_SYSCALL:
                                                    {
                                                        const uint32_t off = wf_ir_aux_lo(ax.imm_u64);
                                                        const uint32_t cnt = wf_ir_aux_hi(ax.imm_u64);
                                                        for (uint32_t k = 0u; k < cnt && !out.oom; k += 1u)
                                                        {
                                                            const uint32_t av = fn->call_args[off + k];
                                                            const int32_t slot = wf_promo_get_agg_slot(
                                                                agg_src_bits, agg_src_idx, old_ni, av);
                                                            if (slot >= 0 && objs[agg_slots[slot].obj].alive != 0u)
                                                            {
                                                                const WfPromoAggSlot as = agg_slots[slot];
                                                                const WfPromoObj* const so = &objs[as.obj];
                                                                const uint8_t cls = wf_promo_call_arg_abi(fn, i, k);
                                                                const uint32_t mk = wf_promo_emit_agg_make(
                                                                    &out, cls, as.sz, pieces, so->piece_first,
                                                                    so->piece_count, as.off, snap_vals + as.snap_off);
                                                                if (call_patch_cnt < call_patch_cap)
                                                                {
                                                                    call_patches[call_patch_cnt++] = (WfPromoCallPatch){
                                                                        .slot = off + k,
                                                                        .val = mk,
                                                                    };
                                                                }
                                                                else
                                                                {
                                                                    out.oom = true;
                                                                }
                                                            }
                                                        }
                                                        if (!out.oom && out.inst_count < out.inst_cap)
                                                        {
                                                            const uint32_t cid = out.inst_count;
                                                            out.insts[cid] = in;
                                                            out.aux[cid] = ax;
                                                            out.inst_count = cid + 1u;
                                                            val_map[i] = cid;
                                                            // Immediately after CALL/CALL_IND, unpack its register-ABI result via AGG_GET.
                                                            if (unpack_ok != NULL && unpack_ok[i] == 255u)
                                                            {
                                                                const uint32_t slot = next_unpack_slot++;
                                                                if (unpack_slot_map != NULL)
                                                                {
                                                                    unpack_ok[i] = 254u;
                                                                    unpack_slot_map[i] = (uint16_t)slot;
                                                                }
                                                                else
                                                                {
                                                                    unpack_ok[i] = (uint8_t)(2u + slot);
                                                                }
                                                                const uint8_t rcls = wf_promo_call_ret_abi(fn, i);
                                                                const uint32_t at = ax.meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
                                                                const uint32_t rsz = (uint32_t)fn->const_pool[at - 1u].lo;
                                                                WfPromoUnpackSlot* const us = &unpack_slots[slot];
                                                                us->v0 = none;
                                                                us->v1 = none;
                                                                us->t0 = 0u;
                                                                us->t1 = 0u;
                                                                if (wf_ir_abi_part(rcls, 0u) != 0u)
                                                                {
                                                                    const uint8_t t0 =
                                                                        wf_promo_abi_part_ty(rcls, 0u, rsz);
                                                                    us->t0 = t0;
                                                                    us->v0 = wf_promo_emit(
                                                                        &out, WF_IR_OP_AGG_GET, t0, 0u, cid, none, none,
                                                                        wf_ir_aux_pack(0u, 0u), 0u, 0u);
                                                                }
                                                                if (wf_ir_abi_part(rcls, 1u) != 0u)
                                                                {
                                                                    const uint8_t t1 =
                                                                        wf_promo_abi_part_ty(rcls, 1u, rsz);
                                                                    us->t1 = t1;
                                                                    us->v1 = wf_promo_emit(
                                                                        &out, WF_IR_OP_AGG_GET, t1, 0u, cid, none, none,
                                                                        wf_ir_aux_pack(8u, 0u), 0u, 0u);
                                                                }
                                                            }
                                                        }
                                                        else
                                                        {
                                                            out.oom = true;
                                                        }
                                                        handled = true;
                                                        break;
                                                    }
                                                    case WF_IR_OP_RET:
                                                    {
                                                        if (in.op0 != none)
                                                        {
                                                            const int32_t slot = wf_promo_get_agg_slot(
                                                                agg_src_bits, agg_src_idx, old_ni, in.op0);
                                                            if (slot >= 0 && objs[agg_slots[slot].obj].alive != 0u)
                                                            {
                                                                const WfPromoAggSlot as = agg_slots[slot];
                                                                const WfPromoObj* const so = &objs[as.obj];
                                                                const uint8_t rcls =
                                                                    (uint8_t)(ax.meta >> BUSTER_WF_IR_ABI_SHIFT);
                                                                const uint32_t m0 = wf_promo_emit_agg_make(
                                                                    &out, rcls, as.sz, pieces, so->piece_first,
                                                                    so->piece_count, as.off, snap_vals + as.snap_off);
                                                                val_map[i] = wf_promo_emit(&out, op, in.ty, in.flags,
                                                                                           m0, none, none, ax.imm_u64,
                                                                                           ax.alias_id, ax.meta);
                                                                handled = true;
                                                            }
                                                        }
                                                        break;
                                                    }
                                                    default:
                                                        break;
                                                }

                                                if (!handled)
                                                {
                                                    if (out.inst_count < out.inst_cap)
                                                    {
                                                        const uint32_t nid = out.inst_count;
                                                        if (nid != i && first_changed == UINT32_MAX)
                                                        {
                                                            first_changed = i;
                                                        }
                                                        out.insts[nid] = in;
                                                        out.aux[nid] = ax;
                                                        out.inst_count = nid + 1u;
                                                        val_map[i] = nid;
                                                    }
                                                    else
                                                    {
                                                        out.oom = true;
                                                    }
                                                }
                                                else if (first_changed == UINT32_MAX)
                                                {
                                                    first_changed = i;
                                                }
                                            }
                                        }

                                        new_bb_cnt[b] = out.inst_count - new_bb_off[b];
                                        if (added_homes > 0u)
                                        {
                                            new_hw_off[b] = out.hw_count;
                                            // Copy existing home_writes of block b.
                                            const uint32_t hw_map_lim = blocks_seq ? b1 : 0u;
                                            for (uint32_t k = 0u; k < blk.hw_count && !out.oom; k += 1u)
                                            {
                                                const WfOptHomeWrite hw = fn->home_writes[blk.hw_off + k];
                                                if (out.hw_count < out.hw_cap)
                                                {
                                                    out.home_writes[out.hw_count++] = (WfOptHomeWrite){
                                                        .home = hw.home,
                                                        .val = wf_promo_map_op(val_map, old_ni, hw_map_lim, hw.val),
                                                    };
                                                }
                                                else
                                                {
                                                    out.oom = true;
                                                }
                                            }
                                            // Emit home_writes for newly promoted cross-block pieces modified in block b (ascending pi order).
                                            if (hw_dirty_cnt > 1u)
                                            {
                                                for (uint32_t d = 1u; d < hw_dirty_cnt; d += 1u)
                                                {
                                                    const uint32_t key = hw_dirty[d];
                                                    uint32_t ipos = d;
                                                    while (ipos > 0u && hw_dirty[ipos - 1u] > key)
                                                    {
                                                        hw_dirty[ipos] = hw_dirty[ipos - 1u];
                                                        ipos -= 1u;
                                                    }
                                                    hw_dirty[ipos] = key;
                                                }
                                            }
                                            for (uint32_t d = 0u; d < hw_dirty_cnt && !out.oom; d += 1u)
                                            {
                                                const uint32_t pi = hw_dirty[d];
                                                const uint32_t h = pieces[pi].home;
                                                const uint32_t hv = cur_val[pi];
                                                if (hv != none && hv != (BUSTER_WF_PROMO_HOME_TAG | h))
                                                {
                                                    if (out.hw_count < out.hw_cap)
                                                    {
                                                        out.home_writes[out.hw_count++] = (WfOptHomeWrite){
                                                            .home = h,
                                                            .val = hv,
                                                        };
                                                    }
                                                    else
                                                    {
                                                        out.oom = true;
                                                    }
                                                }
                                            }
                                            new_hw_cnt[b] = out.hw_count - new_hw_off[b];
                                        }
                                    }

                                    // Pass 4b: Resolve tagged val_map entries, then branchless AVX-512 vpgatherdd remap.
                                    if (!out.oom)
                                    {
                                        const uint32_t new_ni = out.inst_count;
                                        if (first_changed == UINT32_MAX)
                                        {
                                            first_changed = (new_ni != old_ni && old_nh > 0u) ? old_ni : sentinel;
                                        }
                                        for (uint32_t h = 0u; h < old_nh; h += 1u)
                                        {
                                            val_map[old_ni + h] = new_ni + h;
                                        }
                                        val_map[sentinel] = none;
                                        for (uint32_t f = 0u; f < vm_fix_cnt; f += 1u)
                                        {
                                            const uint32_t idx = vm_fixup[f];
                                            val_map[idx] = wf_promo_resolve_final(val_map, new_ni, val_map[idx]);
                                        }
                                        wf_promo_remap_insts_avx512(out.insts, new_ni, out.synth_bits, val_map,
                                                                    first_changed, sentinel);
                                        for (uint32_t f = 0u; f < out.synth_fix_cnt; f += 1u)
                                        {
                                            WfOptInst* const in = &out.insts[out.synth_fixup[f]];
                                            const uint8_t nib =
                                                wf_promo_op_rm_nibble[in->op < WF_IR_OP_COUNT ? in->op : 0u];
                                            if ((nib & 0x2u) != 0u)
                                            {
                                                in->op0 = wf_promo_resolve_final(val_map, new_ni, in->op0);
                                            }
                                            if ((nib & 0x4u) != 0u)
                                            {
                                                in->op1 = wf_promo_resolve_final(val_map, new_ni, in->op1);
                                            }
                                            if ((nib & 0x8u) != 0u)
                                            {
                                                in->op2 = wf_promo_resolve_final(val_map, new_ni, in->op2);
                                            }
                                        }
                                        if (added_homes > 0u)
                                        {
                                            for (uint32_t k = 0u; k < out.hw_count; k += 1u)
                                            {
                                                out.home_writes[k].val =
                                                    wf_promo_resolve_final(val_map, new_ni, out.home_writes[k].val);
                                            }
                                        }

                                        // Commit finalized arrays IN PLACE into mod->insts_buf / existing buffers whenever
                                        // they fit (zero mod->arena minor faults), falling back to mod->arena only if needed.
                                        const uint32_t new_nh = old_nh + added_homes;
                                        const bool keep_staged =
                                            stage_in_mod && old_ni > 256u &&
                                            stage_off + (size_t)new_ni + 4u <= (size_t)mod->insts_cap;
                                        const bool tail_fits =
                                            !keep_staged && at_mod_tail &&
                                            mod_off + (size_t)new_ni + 4u <= (size_t)mod->insts_cap;
                                        const bool reuse_fn_insts =
                                            !in_mod_buf && fn->insts != NULL && fn->aux != NULL &&
                                            fn->insts != (WfOptInst*)wf_opt_empty_tbl && new_ni <= fn->inst_cap;

                                        WfOptInst* fin_insts = NULL;
                                        WfOptInstAux* fin_aux = NULL;
                                        uint32_t fin_inst_cap = 0u;
                                        uint32_t pad_zeros = 4u;
                                        if (keep_staged)
                                        {
                                            fin_insts = out.insts;
                                            fin_aux = out.aux;
                                            fin_inst_cap = new_ni + 1u;
                                        }
                                        else if (tail_fits)
                                        {
                                            fin_insts = fn->insts;
                                            fin_aux = fn->aux;
                                            fin_inst_cap = new_ni + 1u;
                                        }
                                        else if (reuse_fn_insts)
                                        {
                                            fin_insts = fn->insts;
                                            fin_aux = fn->aux;
                                            fin_inst_cap = fn->inst_cap;
                                            pad_zeros = fn->inst_cap - new_ni < 4u ? fn->inst_cap - new_ni : 4u;
                                        }
                                        else
                                        {
                                            fin_insts = (WfOptInst*)wf_opt_ir_arena_alloc(
                                                &mod->arena, ((size_t)new_ni + 4u) * sizeof(WfOptInst), 64u);
                                            fin_aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(
                                                &mod->arena, ((size_t)new_ni + 4u) * sizeof(WfOptInstAux), 64u);
                                            fin_inst_cap = new_ni + 4u;
                                        }

                                        WfOptHomeWrite* fin_hw = fn->home_writes;
                                        uint32_t fin_hw_count = fn->home_write_count;
                                        uint32_t fin_hw_cap = fn->home_write_cap;
                                        if (added_homes > 0u)
                                        {
                                            const bool reuse_hw =
                                                out.hw_count > 0u && out.hw_count <= fn->home_write_cap &&
                                                fn->home_writes != NULL &&
                                                fn->home_writes != (WfOptHomeWrite*)wf_opt_empty_tbl;
                                            fin_hw =
                                                out.hw_count == 0u
                                                    ? (WfOptHomeWrite*)wf_opt_empty_tbl
                                                    : (reuse_hw ? fn->home_writes
                                                                : (WfOptHomeWrite*)wf_opt_ir_arena_alloc(
                                                                      &mod->arena,
                                                                      (size_t)out.hw_count * sizeof(WfOptHomeWrite),
                                                                      64u));
                                            fin_hw_count = out.hw_count;
                                            fin_hw_cap = reuse_hw ? fn->home_write_cap : out.hw_count;
                                        }

                                        uint8_t* const fin_htys =
                                            new_nh == 0u
                                                ? (uint8_t*)wf_opt_empty_tbl
                                                : (added_homes == 0u
                                                       ? fn->home_tys
                                                       : (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)new_nh,
                                                                                         64u));
                                        WfOptConst128* const fin_cp =
                                            out.cp_count == 0u
                                                ? (WfOptConst128*)wf_opt_empty_tbl
                                                : (out.cp_count == fn->const_pool_count
                                                       ? fn->const_pool
                                                       : (WfOptConst128*)wf_opt_ir_arena_alloc(
                                                             &mod->arena, (size_t)out.cp_count * sizeof(WfOptConst128),
                                                             64u));

                                        if (fin_insts != NULL && fin_aux != NULL && fin_hw != NULL &&
                                            fin_htys != NULL && fin_cp != NULL)
                                        {
                                            if (!keep_staged)
                                            {
                                                if (stage_in_mod && (size_t)new_ni > stage_off - mod_off)
                                                {
                                                    memmove(fin_insts, out.insts, (size_t)new_ni * sizeof(WfOptInst));
                                                    memmove(fin_aux, out.aux, (size_t)new_ni * sizeof(WfOptInstAux));
                                                }
                                                else
                                                {
                                                    wf_opt_ssa_copy16_inline(fin_insts, out.insts, new_ni);
                                                    wf_opt_ssa_copy16_inline(fin_aux, out.aux, new_ni);
                                                }
                                            }
                                            if (pad_zeros > 0u)
                                            {
                                                memset(fin_insts + new_ni, 0, (size_t)pad_zeros * sizeof(WfOptInst));
                                                memset(fin_aux + new_ni, 0, (size_t)pad_zeros * sizeof(WfOptInstAux));
                                            }
                                            if (keep_staged)
                                            {
                                                mod->insts_used = (uint32_t)stage_off + new_ni;
                                            }
                                            else if (tail_fits)
                                            {
                                                mod->insts_used = (uint32_t)mod_off + new_ni;
                                            }
                                            // Remap phi_args, call_args, and (when added_homes == 0) home_writes IN PLACE.
                                            if (fn->phi_arg_count > 0u)
                                            {
                                                wf_promo_remap_u32_avx512(fn->phi_args, fn->phi_arg_count, val_map,
                                                                          first_changed, sentinel);
                                            }
                                            if (fn->call_arg_count > 0u)
                                            {
                                                wf_promo_remap_u32_avx512(fn->call_args, fn->call_arg_count, val_map,
                                                                          first_changed, sentinel);
                                                for (uint32_t p = 0u; p < call_patch_cnt; p += 1u)
                                                {
                                                    fn->call_args[call_patches[p].slot] = call_patches[p].val;
                                                }
                                            }
                                            if (added_homes == 0u)
                                            {
                                                if (fn->home_write_count > 0u)
                                                {
                                                    wf_promo_remap_hw_avx512(fn->home_writes, fn->home_write_count,
                                                                             val_map, first_changed, sentinel);
                                                }
                                            }
                                            else
                                            {
                                                if (out.hw_count > 0u)
                                                {
                                                    memcpy(fin_hw, out.home_writes,
                                                           (size_t)out.hw_count * sizeof(WfOptHomeWrite));
                                                }
                                                if (old_nh > 0u)
                                                {
                                                    memcpy(fin_htys, fn->home_tys, (size_t)old_nh);
                                                }
                                                for (uint32_t pi = 0u; pi < total_pieces; pi += 1u)
                                                {
                                                    if (pieces[pi].home != UINT32_MAX)
                                                    {
                                                        fin_htys[pieces[pi].home] = pieces[pi].ty;
                                                    }
                                                }
                                            }
                                            const bool grew_cp = out.cp_count > fn->const_pool_count;
                                            if (grew_cp)
                                            {
                                                memcpy(fin_cp, out.const_pool,
                                                       (size_t)out.cp_count * sizeof(WfOptConst128));
                                            }
                                            fn->insts = fin_insts;
                                            fn->aux = fin_aux;
                                            fn->inst_count = new_ni;
                                            fn->inst_cap = fin_inst_cap;
                                            fn->home_writes = fin_hw;
                                            fn->home_write_count = fin_hw_count;
                                            fn->home_write_cap = fin_hw_cap;
                                            fn->home_tys = fin_htys;
                                            fn->home_count = new_nh;
                                            fn->home_cap = added_homes == 0u ? fn->home_cap : new_nh;
                                            fn->const_pool = fin_cp;
                                            fn->const_pool_count = out.cp_count;
                                            fn->const_pool_cap = grew_cp ? out.cp_count : fn->const_pool_cap;
                                            if (added_homes == 0u)
                                            {
                                                for (uint32_t b = 0u; b < old_nb; b += 1u)
                                                {
                                                    fn->blocks[b].inst_off = new_bb_off[b];
                                                    fn->blocks[b].inst_count = new_bb_cnt[b];
                                                }
                                            }
                                            else
                                            {
                                                for (uint32_t b = 0u; b < old_nb; b += 1u)
                                                {
                                                    fn->blocks[b].inst_off = new_bb_off[b];
                                                    fn->blocks[b].inst_count = new_bb_cnt[b];
                                                    fn->blocks[b].hw_off = new_hw_off[b];
                                                    fn->blocks[b].hw_count = new_hw_cnt[b];
                                                }
                                            }
                                            *out_rewrote = true;
                                        }
                                    }
                                }
                                }
                            }
                        }
                    }
                }
            }
        }
        scratch->used = scratch_saved;
    }
    return scratch_ok;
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
    bool has_alloca_deref;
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
        else if (sc->has_alloca_deref && in.op == WF_IR_OP_BITCAST && in.ty == WF_IR_TY_PTR && fld == 1u)
        {
            sc->fallback = true;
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
                                                           bool allow_union, bool* out_rewrote, bool* out_fallback)
{
    bool ok = true;
    *out_rewrote = false;
    *out_fallback = false;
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
        *out_fallback = nobj > 254u;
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
            *out_fallback = true;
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
                        if (wf_promo_size_ok(sz, true))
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
                    if (((late_mask >> k) & UINT64_C(1)) != 0u && wf_promo_size_ok(lsz, true) && oi < nobj)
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
                    .has_alloca_deref = ssa_hint != NULL && old_ni <= 512u &&
                                        (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_ALLOCA_DEREF) != 0u,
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
                        pty[a] = wf_promo_canon_ty(ty_mask[a], 0u, obj_sz[a], 0u, fn->isa);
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
            *out_fallback = fallback;
        }
    }
    return ok;
}

// Main unified promotion entry point (#6315, #5759).
// Phase 0 collects bb0 <= 64B static allocas on the stack and kills direct call_args/phi_args/home_writes
// escapes via AVX-512 with zero arena allocation; retries on fallback_scratch only if scratch actually OOMs.
// Returns true iff FN was rewritten (so callers invalidate draft_inst identity for inliner row tracking).
static BUSTER_WF_PROMO_SCAL_WARM bool wf_opt_promote_func(WfOptModule* mod, WfOptFunc* fn, WfOptIrArena* scratch,
                                                     WfOptIrArena* fallback, const WfOptSsaBuilder* ssa_hint,
                                                     bool scalar_only)
{
    bool rewrote = false;
    if (fn->block_count != 0u && fn->inst_count != 0u && fn->inst_count <= 262144u)
    {
        const WfOptInst* const insts = fn->insts;
        const WfOptInstAux* const aux = fn->aux;
        const bool allow_union =
            ssa_hint != NULL && (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_SMALL_UNION) != 0u && fn->inst_count <= 512u;
        const bool exact_scalars = scalar_only && ssa_hint != NULL && !allow_union;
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
                    if (wf_promo_size_ok(sz, true))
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
                        wf_promo_size_ok(ssa_hint->late_sub[64u + sub], true))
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
                            if (wf_promo_size_ok(sz, true))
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
                    if (wf_promo_size_ok(ssa_hint->late_sub[64u + k], scalar_only))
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
                    if (id != late_id && insts[id].op0 == BUSTER_WF_IR_VAL_NONE && wf_promo_size_ok(sz, scalar_only))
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
                    if (wf_promo_size_ok(sz, scalar_only))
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
        if (total_cands <= 4096u)
        {
            bool has_agg_param = false;
            const uint32_t p_lim =
                !scalar_only && fn->param_count <= 64u && fn->param_count <= b1 ? fn->param_count : 0u;
            for (uint32_t p = 0u; p < p_lim && !has_agg_param; p += 1u)
            {
                if (insts[p].op == WF_IR_OP_PARAM && insts[p].ty == WF_IR_TY_AGG)
                {
                    const uint8_t cls = (uint8_t)(aux[p].meta >> BUSTER_WF_IR_ABI_SHIFT);
                    const uint32_t asz = wf_ir_aux_hi(aux[p].imm_u64);
                    has_agg_param = (wf_ir_abi_part(cls, 0u) != 0u || wf_ir_abi_part(cls, 1u) != 0u) &&
                                    cls != WF_IR_ABI_X87 && asz >= 1u && asz <= BUSTER_WF_PROMO_MAX_OBJ_BYTES;
                }
            }

            uint64_t alive_mask = 0u;
            const uint32_t* stack_ptr = NULL;
            const uint8_t* sz_ptr = NULL;
            bool proceed = total_cands != 0u;
            if (total_cands == 0u)
            {
                const bool may_unpack =
                    !scalar_only &&
                    (has_agg_param ||
                     (fn->const_pool_count != 0u &&
                      (ssa_hint == NULL || (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_AGG_CALL_RET) != 0u)));
                proceed = may_unpack &&
                          (ssa_hint != NULL ? (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_AGG_STORE) != 0u
                                            : wf_promo_has_agg_store(fn));
            }
            else if (cand_count > 0u && cand_count <= 64u)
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
                if (alive_mask == 0u && late_small_count == 0u)
                {
                    const bool may_unpack =
                        !scalar_only &&
                        (has_agg_param ||
                         (fn->const_pool_count != 0u &&
                          (ssa_hint == NULL || (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_AGG_CALL_RET) != 0u)));
                    proceed = may_unpack &&
                              (ssa_hint != NULL ? (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_AGG_STORE) != 0u
                                                : wf_promo_has_agg_store(fn));
                }
            }
            if (proceed)
            {
                bool run_body = !scalar_only;
                if (scalar_only && total_cands <= 254u)
                {
                    bool need_fallback = false;
                    (void)wf_opt_promote_scalars_fast(mod, fn, scratch, ssa_hint, late_id, late_small_count, lmask,
                                                      cand_count, stack_ptr, sz_ptr, alive_mask, allow_union, &rewrote,
                                                      &need_fallback);
                    run_body = need_fallback && (ssa_hint == NULL || (fn->inst_count <= 512u && (ssa_hint->promo_flags & BUSTER_WF_SSA_PF_ALLOCA_DEREF) != 0u));
                }
                else if (scalar_only && (ssa_hint == NULL || fn->inst_count <= 512u))
                {
                    run_body = true;
                }
                if (run_body &&
                    BUSTER_UNLIKELY(!wf_opt_promote_func_body(mod, fn, scratch, ssa_hint, late_id, late_small_count,
                                                              cand_count, stack_ptr, sz_ptr, alive_mask, has_agg_param,
                                                              scalar_only, &rewrote) &&
                                    fallback != NULL && fallback->base != NULL))
                {
                    (void)wf_opt_promote_func_body(mod, fn, fallback, ssa_hint, late_id, late_small_count, cand_count,
                                                   stack_ptr, sz_ptr, alive_mask, has_agg_param, scalar_only, &rewrote);
                }
            }
            if (rewrote && !scalar_only && (fn->flags & BUSTER_WF_IR_FN_HAS_AGG_OPS) == 0u)
            {
                for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
                {
                    if (fn->insts[i].op >= WF_IR_OP_AGG_GET)
                    {
                        fn->flags |= BUSTER_WF_IR_FN_HAS_AGG_OPS;
                        break;
                    }
                }
            }
        }
    }
    return rewrote;
}
