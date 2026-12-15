// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 1.5: Data-Parallel C17 Preprocessor (Zero-Malloc Contiguous Source Arena,
// Include-Guard/#pragma-once Cache, AVX-512 Macro Filter, Iterative Prosser Hide-Set Expander,
// Full 64-bit Signed/Unsigned #if/#elif Evaluator, and Built-in Linux x86-64 C17 Predefines).
#ifndef BUSTER_C_WAVEFRONT_PP_C
#define BUSTER_C_WAVEFRONT_PP_C

#include "buster/compiler/c_wavefront_base.h"

// ---------------------------------------------------------------------------
// 1. Contiguous Virtual Source Arena & AVX-512 Incremental Line Counter
// ---------------------------------------------------------------------------

BUSTER_WF_WARM_FE
static uint32_t wf_src_arena_alloc_cold(WfEngine* eng, uint32_t bytes)
{
    uint32_t result;
    const uint32_t off = (eng->src_arena_used + 7u) & ~7u;
    if ((uint64_t)off + (uint64_t)bytes + 256u > (uint64_t)BUSTER_WF_VFS_ARENA_BASE)
    {
        eng->failed = true;
        eng->fail_reason = "source arena exhausted";
        result = 0u;
    }
    else
    {
        eng->src_arena_used = off + bytes;
        result = off;
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint32_t wf_src_arena_copy_str_cold(WfEngine* eng, const uint8_t* data, uint32_t len)
{
    const uint32_t off = wf_src_arena_alloc_cold(eng, len + 1u);
    if (off != 0u || !eng->failed)
    {
        if (len > 0u) memcpy(eng->src_arena + off, data, len);
        eng->src_arena[off + len] = '\0';
    }
    return off;
}

// A string token points at the opening quote. Lowering reads the preceding
// bytes for a wide prefix and its identifier boundary. Give copied literals
// their own boundary, even when reusing an arena with dirty alignment gaps.
BUSTER_WF_WARM_FE
static uint32_t wf_src_arena_copy_literal_cold(WfEngine* eng, const uint8_t* data, uint32_t len, uint8_t prefix)
{
    uint32_t result;
    const uint32_t off = wf_src_arena_alloc_cold(eng, len + 3u);
    if (eng->failed)
    {
        result = 0u;
    }
    else
    {
        eng->src_arena[off] = 0u;
        eng->src_arena[off + 1u] = prefix;
        memcpy(eng->src_arena + off + 2u, data, len);
        eng->src_arena[off + 2u + len] = 0u;
        result = off + 2u;
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint32_t wf_vfs_arena_alloc_cold(WfEngine* eng, uint32_t bytes, uint32_t align)
{
    uint32_t result;
    const uint32_t mask = align - 1u;
    uint32_t rel = (eng->vfs_used + mask) & ~mask;
    if (rel < eng->vfs_hole_end && rel + bytes > eng->vfs_hole_start)
    {
        rel = (eng->vfs_hole_end + mask) & ~mask;
    }
    const uint64_t abs_off = (uint64_t)BUSTER_WF_VFS_ARENA_BASE + (uint64_t)rel;
    if (abs_off + (uint64_t)bytes + 256u > (uint64_t)eng->src_map_limit)
    {
        result = 0u;
    }
    else
    {
        eng->vfs_used = rel + bytes;
        result = (uint32_t)abs_off;
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint32_t wf_vfs_arena_copy_str_cold(WfEngine* eng, const uint8_t* data, uint32_t len)
{
    const uint32_t off = wf_vfs_arena_alloc_cold(eng, len + 1u, 8u);
    if (off != 0u)
    {
        if (len > 0u) memcpy(eng->src_arena + off, data, len);
        eng->src_arena[off + len] = '\0';
    }
    return off;
}

BUSTER_WF_WARM_FE
static uint32_t wf_pp_count_newlines_avx512(const uint8_t* p, uint32_t len)
{
    const __m512i vnl = _mm512_set1_epi8('\n');
    uint32_t c0 = 0u;
    uint32_t c1 = 0u;
    uint32_t c2 = 0u;
    uint32_t c3 = 0u;
    uint32_t i = 0u;
    while (i + 256u <= len)
    {
        const uint64_t m0 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + i)), vnl);
        const uint64_t m1 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + i + 64u)), vnl);
        const uint64_t m2 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + i + 128u)), vnl);
        const uint64_t m3 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + i + 192u)), vnl);
        c0 += (uint32_t)__builtin_popcountll(m0);
        c1 += (uint32_t)__builtin_popcountll(m1);
        c2 += (uint32_t)__builtin_popcountll(m2);
        c3 += (uint32_t)__builtin_popcountll(m3);
        i += 256u;
    }
    uint32_t cnt = (c0 + c1) + (c2 + c3);
    while (i + 64u <= len)
    {
        const uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + i)), vnl);
        cnt += (uint32_t)__builtin_popcountll(m);
        i += 64u;
    }
    if (i < len)
    {
        const __mmask64 km = (__mmask64)((UINT64_C(1) << (len - i)) - 1u);
        const uint64_t m = (uint64_t)_mm512_mask_cmpeq_epi8_mask(km, _mm512_maskz_loadu_epi8(km, p + i), vnl);
        cnt += (uint32_t)__builtin_popcountll(m);
    }
    return cnt;
}

BUSTER_WF_WARM_FE
static int32_t wf_pp_line_at_off_cold(WfEngine* eng, uint32_t off)
{
    WfIncFrame* const fr = &eng->inc_stack[eng->inc_depth];
    if (off < fr->src_start) off = fr->src_start;
    if (off > fr->src_end) off = fr->src_end;
    if (off >= fr->line_off)
    {
        fr->line_num += (int32_t)wf_pp_count_newlines_avx512(eng->src + fr->line_off, off - fr->line_off);
        fr->line_off = off;
    }
    else
    {
        fr->line_num -= (int32_t)wf_pp_count_newlines_avx512(eng->src + off, fr->line_off - off);
        fr->line_off = off;
    }
    return fr->line_num > 0 ? fr->line_num : 1;
}

// ---------------------------------------------------------------------------
// 2. Macro Table Helpers, Keyword Restoration, and Dynamic Macros
// ---------------------------------------------------------------------------

static inline bool wf_pp_id_is_defined(const WfEngine* eng, uint32_t id)
{
    return id != 0u && id < BUSTER_WF_MAX_IDENTS &&
           (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
}

static inline uint8_t wf_pp_base_kind_for_id(uint32_t id)
{
    return id <= BUSTER_WF_KW_COUNT ? wf_kw_tok_kind[id] : WF_TOK_IDENT;
}

BUSTER_WF_COLD
static void wf_pp_evict_ident_caches_cold(WfEngine* eng, uint32_t id)
{
    if (!(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
    {
        const uint8_t* const name = eng->str_pool + eng->ident_str_off[id];
        const uint32_t len = (uint32_t)eng->ident_str_len[id];
        if (len != 0u)
        {
            if (len <= 8u)
            {
                const uint64_t k8 = wf_load_key8_safe(name, len);
                const uint32_t h32 = wf_t1s_hash8(k8);
                wf_t1s_update_kind(eng, k8, h32, len, id, WF_TOK_MACRO_IDENT, true);
            }
            else if (len <= 24u)
            {
                // Never set gen = 0 in open-addressed T1! Mark bit 15 (dyn_line) IN PLACE so hot path misses cleanly!
                const __m256i vk = wf_load_key24_safe(name, len);
                const uint64_t h64 = wf_t1_hash24_ymm(vk);
                wf_t1_update_kind(eng, vk, h64, len, id, WF_TOK_MACRO_IDENT, true);
            }
            else if (len <= 56u)
            {
                const __m512i vk = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << len) - 1u), name);
                const uint32_t h = wf_t1l_hash_zmm(vk);
                eng->t1_long[h & BUSTER_WF_T1L_MASK].gen = 0u;
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_update_ident_caches(WfEngine* eng, uint32_t id, uint8_t kind)
{
    bool done = false;
    if (!(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
    {
        if (eng->batch_ident_persist)
        {
            if (!eng->batch_has_dyn_line_override)
            {
                done = true;
            }
            else
            {
                kind = id <= BUSTER_WF_KW_COUNT ? wf_kw_tok_kind[id] : WF_TOK_IDENT;
            }
        }
        if (!done)
        {
            const uint8_t* const name = eng->str_pool + eng->ident_str_off[id];
            const uint32_t len = (uint32_t)eng->ident_str_len[id];
            wf_caches_install_baked(eng, name, len, id, kind);
        }
    }
}

static inline uint64_t wf_pp_finish_baked(const WfEngine* eng, uint64_t res)
{
    uint64_t result;
    bool done = false;
    if (__builtin_expect(eng->batch_ident_persist && eng->has_macros, 0))
    {
        const uint32_t id = (uint32_t)res;
        if (id != 0u && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
        {
            result = (uint64_t)id | ((uint64_t)WF_TOK_MACRO_IDENT << 32);
            done = true;
        }
    }
    if (!done)
    {
        result = res;
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_intern_baked(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    uint64_t result;
    if (len == 0u)
    {
        result = 0u;
    }
    else
    {
        if (__builtin_expect(len <= 8u, 1))
        {
            const uint64_t k8 = wf_load_key8_safe(name, len);
            const uint32_t h32 = wf_t1s_hash8(k8);
            const WfT1Set8* const st = eng->t1s_sets + ((h32 >> (32u - eng->t1s_shift)) & eng->t1s_mask);
            const uint32_t m = (uint32_t)_mm256_cmpeq_epi64_mask(_mm256_load_si256((const __m256i*)st->k),
                                                                 _mm256_set1_epi64x((long long)k8));
            if (__builtin_expect(m != 0u, 1))
            {
                const uint64_t dk = st->dk[(uint32_t)_tzcnt_u32(m) & 3u];
                result = wf_pp_finish_baked(eng, dk & UINT64_C(0x000000ffffffffff));
            }
            else
            {
                const uint64_t res = wf_t1s_intern_8_cold(eng, len, k8, h32);
                result = wf_pp_finish_baked(eng, res & UINT64_C(0x000000ffffffffff));
            }
        }
        else
        {
            if (__builtin_expect(len <= 24u, 1))
            {
                const __m256i vk = wf_load_key24_safe(name, len);
                const uint64_t h64 = wf_t1_hash24_ymm(vk);
                const WfT1Set* const st = eng->t1_sets + ((uint32_t)h64 & eng->t1_mask);
                const __m512i vset = _mm512_load_si512((const void*)st);
                const __m256i vk_g = _mm256_insert_epi64(vk, (long long)((uint64_t)eng->t1_gen << 48), 3);
                const __m512i vk2 = _mm512_broadcast_i64x4(vk_g);
                const __m512i vmask = _mm512_setr_epi64(
                    -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000),
                    -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
                const uint32_t diff = (uint32_t)_mm512_test_epi64_mask(_mm512_xor_si512(vset, vk2), vmask);
                const uint32_t m0 = (diff & 0x0fu) != 0u;
                const uint32_t m1 = (diff & 0xf0u) != 0u;
                if (__builtin_expect((m0 & m1) == 0u, 1))
                {
                    const WfT1Entry* const hit = m0 ? &st->w[1] : &st->w[0];
                    result = wf_pp_finish_baked(eng, (uint64_t)hit->data | ((uint64_t)hit->kind << 32));
                }
                else
                {
                    WfT1Entry* const e = wf_t1_intern_24_entry_cold(eng, len, vk, h64);
                    result = e != NULL ? wf_pp_finish_baked(eng, (uint64_t)e->data | ((uint64_t)e->kind << 32)) : 0u;
                }
            }
            else
            {
                if (__builtin_expect(len <= 56u, 1))
                {
                    const __m512i vk = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << len) - 1u), name);
                    const uint32_t hash = wf_t1l_hash_zmm(vk);
                    WfT1LongEntry* const el = eng->t1_long + (hash & BUSTER_WF_T1L_MASK);
                    const __m512i vk_g = _mm512_mask_blend_epi64((__mmask8)0x80, vk, _mm512_set1_epi64((long long)((uint64_t)eng->t1_gen << 48)));
                    const __m512i vm = _mm512_setr_epi64(-1LL, -1LL, -1LL, -1LL, -1LL, -1LL, -1LL, (long long)UINT64_C(0xffff000000000000));
                    if (__builtin_expect(_mm512_test_epi64_mask(_mm512_xor_si512(_mm512_load_si512((const void*)el), vk_g), vm) == 0, 1))
                    {
                        result = wf_pp_finish_baked(eng, (uint64_t)el->data | ((uint64_t)el->kind << 32));
                    }
                    else
                    {
                        uint8_t padded[64] __attribute__((aligned(64)));
                        _mm512_store_si512((void*)padded, vk);
                        const uint64_t res = wf_intern_l2(eng, padded, len, hash, 1u);
                        const uint32_t id = (uint32_t)res;
                        const uint8_t kind = (uint8_t)(res >> 32);
                        if (id != 0u && !wf_id_needs_dyn_line(eng, id, kind))
                        {
                            wf_t1l_install_zmm(eng, hash, vk, id, kind);
                        }
                        result = res;
                    }
                }
                else
                {
                    const uint32_t hash = wf_hash_long(name, len);
                    result = wf_intern_l2(eng, name, len, hash, 1u);
                }
            }
        }
    }
    return result;
}

static inline uint32_t wf_pp_intern_raw(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    return (uint32_t)wf_pp_intern_baked(eng, name, len);
}

static inline __attribute__((always_inline)) void wf_pp_install_macro_hashed(
    WfEngine* eng, uint32_t id, const WfMacro* m, bool is_new_ident,
    const uint8_t* name, uint32_t len, uint32_t hash, WfT1Entry* t1e)
{
    bool done = false;
    if (!(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
    {
        uint32_t mid = eng->macro_of_ident[id];
        if (mid == 0u)
        {
            if (__builtin_expect(eng->macro_count + 1u >= BUSTER_WF_MAX_MACROS, 0))
            {
                wf_fail_cold(eng, "macro table capacity exceeded");
                done = true;
            }
            else
            {
                mid = ++eng->macro_count;
                eng->macro_of_ident[id] = (uint16_t)mid;
                eng->macro_ident_id[mid] = id;
            }
        }
        if (!done)
        {
            WfMacro mm = *m;
            mm.ident_id = id;
            mm.cached_gen = 0u;
            mm.cached_mode = 0u;
            mm.cached_need = 0u;
            mm.cached_has_flt = 0u;
            mm.cached_pad = 0u;
            if (mm.mac_kind == WF_MAC_EMPTY)
            {
                mm.flags |= BUSTER_WF_MAC_ALWAYS_PLAIN;
            }
            else if (mm.mac_kind == WF_MAC_SINGLE)
            {
                const uint8_t sk = mm.single_kind;
                if (sk != WF_TOK_IDENT && !(sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST) &&
                    sk != WF_TOK_MACRO_IDENT && sk != WF_TOK_OTHER &&
                    sk != WF_TOK_PP_EMPTY && sk != WF_TOK_PP_PLACEMARKER)
                {
                    mm.flags |= BUSTER_WF_MAC_ALWAYS_PLAIN;
                }
            }
            eng->macros[mid] = mm;
            wf_pp_sync_mac_fast(eng, mid, &mm);
            eng->macro_pdep[mid] = 0u;
            (void)is_new_ident;
            wf_pp_bump_macro_ver(eng, id);
            eng->is_macro_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
            eng->is_defined_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
            eng->defined_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
            eng->has_macros = true;
            eng->has_defines = true;
            const bool has_line = ((mm.flags & BUSTER_WF_MAC_HAS_LINE) != 0u) ||
                                  (eng->line_ident_id != 0u && id == eng->line_ident_id);
            if (__builtin_expect((mm.flags & BUSTER_WF_MAC_HAS_LINE) != 0u, 0))
            {
                eng->pp_has_line_macros = true;
            }
            if (__builtin_expect(eng->batch_ident_persist, 0))
            {
                if (!has_line)
                {
                    done = true;
                }
                else
                {
                    eng->batch_has_dyn_line_override = true;
                }
            }
            if (!done)
            {
                const uint8_t tk = eng->batch_ident_persist ? (id <= BUSTER_WF_KW_COUNT ? wf_kw_tok_kind[id] : WF_TOK_IDENT) : WF_TOK_MACRO_IDENT;
                if (__builtin_expect(t1e != NULL, 1))
                {
                    t1e->kind = tk;
                    t1e->gen = (uint16_t)(eng->t1_gen | (has_line ? 0x8000u : 0u));
                }
                else if (len <= 8u)
                {
                    const uint64_t k8 = wf_load_key8_safe(name, len);
                    wf_t1s_update_kind(eng, k8, hash, len, id, tk, has_line);
                }
                else if (len <= 24u)
                {
                    const __m256i vk = wf_load_key24_safe(name, len);
                    const uint64_t h64 = wf_t1_hash24_ymm(vk);
                    wf_t1_update_kind(eng, vk, h64, len, id, tk, has_line);
                }
                else if (len <= 56u)
                {
                    if (has_line)
                    {
                        eng->t1_long[hash & BUSTER_WF_T1L_MASK].gen = 0u;
                    }
                    else
                    {
                        const __m512i vkl = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << len) - 1u), name);
                        wf_t1l_install_zmm(eng, hash, vkl, id, tk);
                    }
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_install_macro_struct(WfEngine* eng, uint32_t id, const WfMacro* m, bool is_new_ident)
{
    if (!(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
    {
        const uint8_t* const name = eng->str_pool + eng->ident_str_off[id];
        const uint32_t len = (uint32_t)eng->ident_str_len[id];
        const uint32_t hash = len <= 24u ? wf_hash_24_u32(name, len) : wf_hash_long(name, len);
        wf_pp_install_macro_hashed(eng, id, m, is_new_ident, name, len, hash, NULL);
    }
}

BUSTER_WF_WARM_FE static void wf_hdr_rec_use_macro_cold(WfEngine* eng, uint32_t mid);
BUSTER_WF_WARM_FE static void wf_hdr_rec_abort_cold(WfEngine* eng);

BUSTER_WF_WARM_FE
static void wf_pp_undef_id(WfEngine* eng, uint32_t id)
{
    if (__builtin_expect(eng->pp_baked_lazy, 0)) wf_materialize_baked_pp_cold(eng);
    if (!(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
    {
        if (__builtin_expect(eng->hdr_rec_active, 0))
        {
            wf_hdr_rec_mac_eff_cold(eng, id, eng->str_pool + eng->ident_str_off[id], (uint32_t)eng->ident_str_len[id], 0u, 0u, 0u, 0u);
        }
        eng->is_defined_bits[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
        if (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u)
        {
            const uint32_t old_mid = eng->macro_of_ident[id];
            if (old_mid != 0u && old_mid < BUSTER_WF_MAX_MACROS) eng->mac_fast[old_mid].fast_tag = 0u;
            eng->is_macro_bits[id >> 6] &= ~(UINT64_C(1) << (id & 63u));
            eng->macro_of_ident[id] = 0u;
            wf_pp_bump_macro_ver(eng, id);
            wf_pp_update_ident_caches(eng, id, wf_pp_base_kind_for_id(id));
        }
    }
}

BUSTER_WF_WARM_FE static void wf_pp_parse_macro_body_cold(WfEngine* eng, uint32_t mid, bool allow_work_in);
BUSTER_WF_WARM_FE static void wf_pp_materialize_macro_cold(WfEngine* eng, uint32_t mid);

BUSTER_WF_WARM_FE
static void wf_pp_save_plan_deps_cold(WfEngine* eng, uint32_t mid, const uint32_t* dep_ids, uint32_t dep_cnt, bool overflow)
{
    bool done = false;
    if (!(mid == 0u || mid >= BUSTER_WF_MAX_MACROS))
    {
        if (overflow)
        {
            eng->macro_pdep[mid] = UINT32_MAX;
        }
        else
        {
            uint32_t uniq[128];
            uint32_t n = 0u;
            uint64_t seen_bloom = 0u;
            const uint32_t self_id = eng->macros[mid].ident_id;
            for (uint32_t i = 0u; i < dep_cnt; i += 1u)
            {
                const uint32_t id = dep_ids[i];
                if (id == 0u || id == self_id || id >= BUSTER_WF_MAX_IDENTS) continue;
                const uint64_t bbit = UINT64_C(1) << (id & 63u);
                bool dup = false;
                if (__builtin_expect((seen_bloom & bbit) != 0u, 0))
                {
                    for (uint32_t j = 0u; j < n; j += 1u)
                    {
                        if (uniq[j] == id) { dup = true; break; }
                    }
                }
                if (!dup)
                {
                    if (n >= 128u)
                    {
                        eng->macro_pdep[mid] = UINT32_MAX;
                        done = true;
                        break;
                    }
                    seen_bloom |= bbit;
                    uniq[n++] = id;
                }
            }
            if (!done)
            {
                for (uint32_t i = 0u; !done && i < n; i += 1u)
                {
                    const uint32_t id = uniq[i];
                    if (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) == 0u) continue;
                    const uint32_t smid = eng->macro_of_ident[id];
                    if (smid == 0u || smid == mid || smid >= BUSTER_WF_MAX_MACROS) continue;
                    const WfMacro* const sm = &eng->macros[smid];
                    if (sm->mac_kind == WF_MAC_SINGLE)
                    {
                        const uint8_t sk = sm->single_kind;
                        if (sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST))
                        {
                            const uint32_t sid = sm->single_data;
                            if (sid != 0u && sid != self_id && sid < BUSTER_WF_MAX_IDENTS)
                            {
                                const uint64_t sbit = UINT64_C(1) << (sid & 63u);
                                bool sdup = false;
                                if ((seen_bloom & sbit) != 0u)
                                {
                                    for (uint32_t j = 0u; j < n; j += 1u) { if (uniq[j] == sid) { sdup = true; break; } }
                                }
                                if (!sdup)
                                {
                                    if (n >= 128u)
                                    {
                                        eng->macro_pdep[mid] = UINT32_MAX;
                                        done = true;
                                        break;
                                    }
                                    seen_bloom |= sbit;
                                    uniq[n++] = sid;
                                }
                            }
                        }
                    }
                    const uint32_t sl = eng->macro_pdep[smid];
                    if (sl == UINT32_MAX)
                    {
                        eng->macro_pdep[mid] = UINT32_MAX;
                        done = true;
                        break;
                    }
                    if (sl == 0u) continue;
                    const uint32_t ss = sl >> 8;
                    const uint32_t sn = sl & 0xffu;
                    const WfPlanDep* const sdeps = eng->pp_plan_deps + ss;
                    for (uint32_t k = 0u; k < sn; k += 1u)
                    {
                        const uint32_t sid = sdeps[k].id;
                        if (sid == 0u || sid == self_id || sid >= BUSTER_WF_MAX_IDENTS) continue;
                        const uint64_t sbit = UINT64_C(1) << (sid & 63u);
                        bool sdup = false;
                        if ((seen_bloom & sbit) != 0u)
                        {
                            for (uint32_t j = 0u; j < n; j += 1u)
                            {
                                if (uniq[j] == sid) { sdup = true; break; }
                            }
                        }
                        if (!sdup)
                        {
                            if (n >= 128u)
                            {
                                eng->macro_pdep[mid] = UINT32_MAX;
                                done = true;
                                break;
                            }
                            seen_bloom |= sbit;
                            uniq[n++] = sid;
                        }
                    }
                }
                if (!done)
                {
                    if (n == 0u)
                    {
                        eng->macro_pdep[mid] = 0u;
                    }
                    else
                    {
                        if (eng->pp_plan_dep_used + n > eng->pp_plan_dep_cap)
                        {
                            eng->macro_pdep[mid] = UINT32_MAX;
                        }
                        else
                        {
                            const uint32_t start = eng->pp_plan_dep_used;
                            for (uint32_t i = 0u; i < n; i += 1u)
                            {
                                const uint32_t id = uniq[i];
                                eng->pp_plan_deps[start + i] = (WfPlanDep){ .id = id, .ver = eng->ident_mac_ver[id] };
                                eng->pp_plan_dep_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
                            }
                            eng->pp_plan_dep_used = start + n;
                            eng->macro_pdep[mid] = (start << 8) | n;
                        }
                    }
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static bool wf_pp_plan_revalidate_cold(WfEngine* eng, uint32_t mid, WfMacro* mac, uint32_t mac_gen)
{
    bool result;
    bool done = false;
    if (mac->cached_mode == 0u || mac->cached_gen == 0u || mid == 0u || mid >= BUSTER_WF_MAX_MACROS)
    {
        result = false;
    }
    else
    {
        const uint32_t sl = eng->macro_pdep[mid];
        if (sl == UINT32_MAX)
        {
            result = false;
        }
        else
        {
            if (sl != 0u)
            {
                const uint32_t s = sl >> 8;
                const uint32_t n = sl & 0xffu;
                const WfPlanDep* const deps = eng->pp_plan_deps + s;
                const uint32_t* const vers = eng->ident_mac_ver;
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    if (vers[deps[i].id] != deps[i].ver)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                }
            }
            if (!done)
            {
                mac->cached_gen = mac_gen;
                if (eng->mac_fast[mid].fast_tag >= 5u && mac_gen < 65535u)
                {
                    eng->mac_fast[mid].aux = (uint16_t)mac_gen;
                }
                result = true;
            }
        }
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_pp_plan_valid(WfEngine* eng, uint32_t mid, WfMacro* mac, uint32_t mac_gen)
{
    bool result;
    if (__builtin_expect(mac->cached_gen == mac_gen, 1))
    {
        result = true;
    }
    else
    {
        result = wf_pp_plan_revalidate_cold(eng, mid, mac, mac_gen);
    }
    return result;
}

static inline bool wf_pp_plan_hs_disjoint(const WfEngine* eng, uint32_t mid, uint32_t hs_off, uint8_t hs_len)
{
    bool result;
    bool done = false;
    if (hs_len == 0u)
    {
        result = true;
    }
    else
    {
        if (mid == 0u || mid >= BUSTER_WF_MAX_MACROS)
        {
            result = false;
        }
        else
        {
            const uint32_t sl = eng->macro_pdep[mid];
            if (sl == 0u)
            {
                result = true;
            }
            else
            {
                if (sl == UINT32_MAX)
                {
                    result = false;
                }
                else
                {
                    const uint32_t s = sl >> 8;
                    const uint32_t n = sl & 0xffu;
                    const WfPlanDep* const deps = eng->pp_plan_deps + s;
                    const uint32_t* const hs = eng->pp_hs_pool + hs_off;
                    for (uint32_t j = 0u; !done && j < (uint32_t)hs_len; j += 1u)
                    {
                        const uint32_t hid = hs[j];
                        for (uint32_t i = 0u; i < n; i += 1u)
                        {
                            if (deps[i].id == hid)
                            {
                                result = false;
                                done = true;
                                break;
                            }
                        }
                    }
                    if (!done)
                    {
                        result = true;
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static void wf_pp_get_macro_slow_cold(WfEngine* eng, uint32_t mid)
{
    bool done = false;
    if (eng->hdr_rec_active)
    {
        wf_hdr_rec_use_macro_cold(eng, mid);
    }
    if (eng->pp_dep_capture_on != 0u)
    {
        const uint32_t cnt = eng->pp_dep_capture_cnt;
        for (uint32_t i = 0u; i < cnt; i += 1u)
        {
            if (eng->pp_dep_capture_mids[i] == mid)
            {
                done = true;
                break;
            }
        }
        if (!done)
        {
            if (cnt < 64u) eng->pp_dep_capture_mids[eng->pp_dep_capture_cnt++] = mid;
            else eng->pp_dep_capture_cnt = 65u;
        }
    }
}

static inline __attribute__((always_inline)) WfMacro* wf_pp_get_macro(WfEngine* eng, uint32_t mid)
{
    WfMacro* const m = &eng->macros[mid];
    if (__builtin_expect(m->mac_kind == WF_MAC_LAZY, 0))
    {
        wf_pp_materialize_macro_cold(eng, mid);
    }
    if (__builtin_expect((uint8_t)eng->hdr_rec_active | eng->pp_dep_capture_on, 0))
    {
        wf_pp_get_macro_slow_cold(eng, mid);
    }
    return m;
}

BUSTER_WF_WARM_FE
static void wf_pp_save_flat_deps_cold(WfEngine* eng, uint32_t mid, const uint32_t* dep_mids, uint32_t dep_cnt)
{
    bool done = false;
    if (!(!(eng->batch_mode || eng->hdr_cache_enabled) || mid == 0u || mid >= BUSTER_WF_MAX_MACROS))
    {
        if (dep_cnt == 0u)
        {
            eng->macro_flat_dep[mid] = 0u;
        }
        else
        {
            uint32_t merged[64];
            uint32_t mcnt = 0u;
            const uint32_t mac_gen = eng->pp_macro_gen;
            for (uint32_t i = 0u; !done && i < dep_cnt; i += 1u)
            {
                const uint32_t d = dep_mids[i];
                if (d == 0u || d == mid || d >= BUSTER_WF_MAX_MACROS) continue;
                bool dup = false;
                for (uint32_t j = 0u; j < mcnt; j += 1u)
                {
                    if (merged[j] == d) { dup = true; break; }
                }
                if (!dup)
                {
                    if (mcnt >= 64u)
                    {
                        eng->macro_flat_dep[mid] = UINT32_MAX;
                        done = true;
                        break;
                    }
                    merged[mcnt++] = d;
                }
                WfMacro* const dm = &eng->macros[d];
                if (wf_pp_plan_valid(eng, d, dm, mac_gen) && dm->cached_mode >= 4u)
                {
                    const uint32_t sub = eng->macro_flat_dep[d];
                    if (sub == UINT32_MAX)
                    {
                        eng->macro_flat_dep[mid] = UINT32_MAX;
                        done = true;
                        break;
                    }
                    if (sub != 0u)
                    {
                        const uint32_t ss = sub >> 8;
                        const uint32_t sn = sub & 0xffu;
                        for (uint32_t k = 0u; k < sn; k += 1u)
                        {
                            const uint32_t sd = eng->pp_flat_deps[ss + k];
                            if (sd == 0u || sd == mid) continue;
                            bool sdup = false;
                            for (uint32_t j = 0u; j < mcnt; j += 1u)
                            {
                                if (merged[j] == sd) { sdup = true; break; }
                            }
                            if (!sdup)
                            {
                                if (mcnt >= 64u)
                                {
                                    eng->macro_flat_dep[mid] = UINT32_MAX;
                                    done = true;
                                    break;
                                }
                                merged[mcnt++] = sd;
                            }
                        }
                    }
                }
            }
            if (!done)
            {
                if (mcnt == 0u)
                {
                    eng->macro_flat_dep[mid] = 0u;
                }
                else
                {
                    if (eng->pp_flat_dep_used + mcnt > eng->pp_flat_dep_cap)
                    {
                        eng->macro_flat_dep[mid] = UINT32_MAX;
                    }
                    else
                    {
                        const uint32_t s = eng->pp_flat_dep_used;
                        for (uint32_t i = 0u; i < mcnt; i += 1u)
                        {
                            eng->pp_flat_deps[s + i] = merged[i];
                        }
                        eng->pp_flat_dep_used = s + mcnt;
                        eng->macro_flat_dep[mid] = (s << 8) | mcnt;
                    }
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_replay_flat_deps_cold(WfEngine* eng, uint32_t mid)
{
    if (!(mid == 0u || mid >= BUSTER_WF_MAX_MACROS))
    {
        const uint32_t sl = eng->macro_flat_dep[mid];
        if (sl != 0u)
        {
            if (__builtin_expect(sl == UINT32_MAX, 0))
            {
                wf_hdr_rec_abort_cold(eng);
            }
            else
            {
                const uint32_t s = sl >> 8;
                const uint32_t n = sl & 0xffu;
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    const uint32_t dmid = eng->pp_flat_deps[s + i];
                    if (dmid != 0u && dmid != mid) wf_hdr_rec_use_macro_cold(eng, dmid);
                }
            }
        }
    }
}

static inline __attribute__((always_inline)) void wf_pp_replay_flat_deps(WfEngine* eng, uint32_t mid)
{
    if (__builtin_expect(eng->hdr_rec_active, 0))
    {
        wf_pp_replay_flat_deps_cold(eng, mid);
    }
}

// ---------------------------------------------------------------------------
// 2b. Persistent Cross-TU Dependency-Tracked Pre-Tokenized Header Replay Cache
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static WfHdrReplayPool* wf_hdr_pool_ensure_cold(WfEngine* eng)
{
    WfHdrReplayPool* result;
    if (eng->hdr_pool != NULL)
    {
        result = eng->hdr_pool;
    }
    else
    {
        void* const p = mmap(NULL, sizeof(WfHdrReplayPool), PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED)
        {
            result = NULL;
        }
        else
        {
            (void)madvise(p, sizeof(WfHdrReplayPool), MADV_NOHUGEPAGE);
            eng->hdr_pool = (WfHdrReplayPool*)p;
            eng->hdr_pool->str_used = 1u;
            result = eng->hdr_pool;
        }
    }
    return result;
}

static inline bool wf_hdr_replay_on(const WfEngine* eng)
{
    return eng->batch_mode || eng->hdr_cache_enabled;
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_clear_tables_cold(WfHdrRecorder* rec);

BUSTER_WF_COLD
static void wf_hdr_pool_reset_cold(WfEngine* eng)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    eng->hdr_rec_active = false;
    eng->hdr_rec = NULL;
    eng->hdr_replay_var = NULL;
    if (pool != NULL)
    {
        while (pool->rec_depth > 0u)
        {
            pool->rec_depth -= 1u;
            wf_hdr_rec_clear_tables_cold(&pool->rec_stack[pool->rec_depth]);
        }
        if (pool->var_count > 0u || eng->hdr_cache_enabled)
        {
            memset(pool->ino_ht, 0, sizeof(pool->ino_ht));
        }
        pool->var_count = 0u;
        pool->tok_used = 0u;
        pool->dep_used = 0u;
        pool->sym_used = 0u;
        pool->mac_used = 0u;
        pool->hdr_used = 0u;
        pool->i64_used = 0u;
        pool->f64_used = 0u;
        pool->str_used = 1u;
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_clear_tables_cold(WfHdrRecorder* rec)
{
    for (uint32_t i = 0u; i < rec->dep_count; i += 1u) rec->dep_ht[rec->dep_ht_dirty[i]] = 0u;
    for (uint32_t i = 0u; i < rec->sym_count; i += 1u) rec->sym_ht[rec->sym_ht_dirty[i]] = 0u;
    for (uint32_t i = 0u; i < rec->ldef_count; i += 1u) rec->ldef_ht[rec->ldef_ht_dirty[i]] = 0u;
    rec->tok_count = 0u;
    rec->dep_count = 0u;
    rec->sym_count = 0u;
    rec->mac_count = 0u;
    rec->ldef_count = 0u;
    rec->i64_count = 0u;
    rec->f64_count = 0u;
    rec->used_kw_mask[0] = 0u;
    rec->used_kw_mask[1] = 0u;
    rec->ldef_kw_mask[0] = 0u;
    rec->ldef_kw_mask[1] = 0u;
    rec->has_float = false;
    rec->used_inc_next = false;
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_abort_cold(WfEngine* eng)
{
    if (eng->hdr_rec_active && eng->hdr_pool != NULL && eng->hdr_rec != NULL)
    {
        WfHdrReplayPool* const pool = eng->hdr_pool;
        WfHdrRecorder* const rec = eng->hdr_rec;
        rec->aborted = true;
        if (pool->var_count == rec->var_count_start) pool->str_used = rec->str_rec_start;
        wf_hdr_rec_clear_tables_cold(rec);
        eng->hdr_rec_active = false;
    }
}

static inline uint32_t wf_hdr_pool_add_str(WfHdrReplayPool* pool, const uint8_t* name, uint32_t len)
{
    uint32_t result;
    if (pool->str_used + len + 1u > BUSTER_WF_HR_STR_CAP)
    {
        result = 0u;
    }
    else
    {
        const uint32_t off = pool->str_used;
        if (len > 0u) memcpy(pool->strs + off, name, len);
        pool->strs[off + len] = 0;
        pool->str_used = off + len + 1u;
        result = off;
    }
    return result;
}

static inline bool wf_hdr_rec_is_local_def(const WfHdrReplayPool* pool, const WfHdrRecorder* rec,
                                           const uint8_t* name, uint32_t len, uint32_t hash)
{
    bool result;
    bool done = false;
    uint32_t slot = hash & 8191u;
    for (uint32_t pr = 0u; pr < 64u; pr += 1u)
    {
        const uint16_t e = rec->ldef_ht[slot];
        if (e == 0u)
        {
            result = false;
            done = true;
            break;
        }
        const uint32_t idx = (uint32_t)e - 1u;
        if (rec->ldef_hashes[idx] == hash && (uint32_t)rec->ldef_name_len[idx] == len &&
            memcmp(pool->strs + rec->ldef_name_off[idx], name, len) == 0)
        {
            result = true;
            done = true;
            break;
        }
        slot = (slot + 1u) & 8191u;
    }
    if (!done)
    {
        result = false;
    }
    return result;
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_mark_local_def_cold(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash, uint32_t name_off)
{
    bool done = false;
    WfHdrReplayPool* const pool = eng->hdr_pool;
    WfHdrRecorder* const rec = eng->hdr_rec;
    if (!(rec == NULL || rec->aborted))
    {
        uint32_t slot = hash & 8191u;
        for (uint32_t pr = 0u; pr < 64u; pr += 1u)
        {
            const uint16_t e = rec->ldef_ht[slot];
            if (e == 0u)
            {
                if (rec->ldef_count >= BUSTER_WF_HR_REC_MAX_LDEFS)
                {
                    wf_hdr_rec_abort_cold(eng);
                    done = true;
                    break;
                }
                const uint32_t idx = rec->ldef_count++;
                rec->ldef_hashes[idx] = hash;
                rec->ldef_name_off[idx] = name_off;
                rec->ldef_name_len[idx] = (uint16_t)len;
                rec->ldef_ht[slot] = (uint16_t)(idx + 1u);
                rec->ldef_ht_dirty[idx] = (uint16_t)slot;
                done = true;
                break;
            }
            const uint32_t idx = (uint32_t)e - 1u;
            if (rec->ldef_hashes[idx] == hash && (uint32_t)rec->ldef_name_len[idx] == len &&
                memcmp(pool->strs + rec->ldef_name_off[idx], name, len) == 0)
            {
                done = true;
                break;
            }
            slot = (slot + 1u) & 8191u;
        }
        if (!done)
        {
            wf_hdr_rec_abort_cold(eng);
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_dep_cold(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t hash, uint8_t kind, uint64_t def_hash)
{
    bool done = false;
    if (!(!eng->hdr_rec_active || eng->hdr_pool == NULL || eng->hdr_rec == NULL))
    {
        WfHdrReplayPool* const pool = eng->hdr_pool;
        WfHdrRecorder* const rec = eng->hdr_rec;
        if (!(rec->aborted || name_len == 0u || name_len > 65000u))
        {
            if (!wf_hdr_rec_is_local_def(pool, rec, name, name_len, hash))
            {
                uint32_t slot = hash & 1023u;
                for (uint32_t pr = 0u; pr < 64u; pr += 1u)
                {
                    const uint16_t e = rec->dep_ht[slot];
                    if (e == 0u)
                    {
                        if (rec->dep_count >= BUSTER_WF_HR_REC_MAX_DEPS)
                        {
                            wf_hdr_rec_abort_cold(eng);
                            done = true;
                            break;
                        }
                        const uint32_t noff = wf_hdr_pool_add_str(pool, name, name_len);
                        if (noff == 0u)
                        {
                            wf_hdr_rec_abort_cold(eng);
                            done = true;
                            break;
                        }
                        const uint32_t idx = rec->dep_count++;
                        const uint32_t bid = eng->batch_ident_persist ? wf_intern_len_hash(eng, name, name_len, hash) : 0u;
                        rec->deps[idx] = (WfHdrDep){
                            .name_off = noff,
                            .hash = hash,
                            .batch_id = bid,
                            .name_len = (uint16_t)name_len,
                            .kind = kind,
                            .pad = 0u,
                            .def_hash = def_hash,
                        };
                        rec->dep_ht[slot] = (uint16_t)(idx + 1u);
                        rec->dep_ht_dirty[idx] = (uint16_t)slot;
                        done = true;
                        break;
                    }
                    const uint32_t idx = (uint32_t)e - 1u;
                    WfHdrDep* const d = &rec->deps[idx];
                    if (d->hash == hash && (uint32_t)d->name_len == name_len &&
                        memcmp(pool->strs + d->name_off, name, name_len) == 0)
                    {
                        if (d->kind == 2u && kind == 1u)
                        {
                            d->kind = 1u;
                            d->def_hash = def_hash;
                        }
                        done = true;
                        break;
                    }
                    slot = (slot + 1u) & 1023u;
                }
                if (!done)
                {
                    wf_hdr_rec_abort_cold(eng);
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_dep_id_cold(WfEngine* eng, uint32_t id, uint8_t kind, uint64_t def_hash)
{
    if (!(!eng->hdr_rec_active || id == 0u || id >= BUSTER_WF_MAX_IDENTS))
    {
        const uint8_t* const name = eng->str_pool + eng->ident_str_off[id];
        const uint32_t len = (uint32_t)eng->ident_str_len[id];
        if (len != 0u)
        {
            const uint32_t hash = len <= 24u ? wf_hash_24_u32(name, len) : wf_hash_long(name, len);
            wf_hdr_rec_dep_cold(eng, name, len, hash, kind, def_hash);
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_use_macro_cold(WfEngine* eng, uint32_t mid)
{
    if (!(!eng->hdr_rec_active || eng->hdr_pool == NULL || eng->hdr_rec == NULL || mid == 0u))
    {
        WfHdrRecorder* const rec = eng->hdr_rec;
        if (!rec->aborted)
        {
            const WfMacro* const m = &eng->macros[mid];
            if (m->mac_kind == WF_MAC_DYNAMIC)
            {
                wf_hdr_rec_abort_cold(eng);
            }
            else
            {
                wf_hdr_rec_dep_id_cold(eng, m->ident_id, 1u, eng->macro_def_hash[mid]);
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_mac_eff_cold(WfEngine* eng, uint32_t id, const uint8_t* name, uint32_t name_len,
                                    uint8_t eff_kind, uint32_t val_a, uint32_t val_b, uint64_t def_hash)
{
    bool done = false;
    if (!(!eng->hdr_rec_active || eng->hdr_pool == NULL || eng->hdr_rec == NULL))
    {
        WfHdrReplayPool* const pool = eng->hdr_pool;
        WfHdrRecorder* const rec = eng->hdr_rec;
        if (!(rec->aborted || name_len == 0u || name_len > 65000u))
        {
            if (rec->mac_count >= BUSTER_WF_HR_REC_MAX_MACS)
            {
                wf_hdr_rec_abort_cold(eng);
            }
            else
            {
                if (eff_kind == 3u && val_a < BUSTER_WF_VFS_ARENA_BASE)
                {
                    const uint32_t voff = wf_vfs_arena_alloc_cold(eng, val_b + 2u, 8u);
                    if (voff < BUSTER_WF_VFS_ARENA_BASE)
                    {
                        wf_hdr_rec_abort_cold(eng);
                        done = true;
                    }
                    else
                    {
                        if (val_b > 0u) memcpy(eng->src_arena + voff, eng->src + val_a, val_b);
                        eng->src_arena[voff + val_b] = '\n';
                        eng->src_arena[voff + val_b + 1u] = '\0';
                        val_a = voff;
                    }
                }
                if (!done)
                {
                    const uint32_t noff = wf_hdr_pool_add_str(pool, name, name_len);
                    if (noff == 0u)
                    {
                        wf_hdr_rec_abort_cold(eng);
                    }
                    else
                    {
                        const uint32_t hash = name_len <= 24u ? wf_hash_24_u32(name, name_len) : wf_hash_long(name, name_len);
                        const uint32_t bid = eng->batch_ident_persist ? (id != 0u ? id : wf_intern_len_hash(eng, name, name_len, hash)) : 0u;
                        rec->macs[rec->mac_count++] = (WfHdrMacEff){
                            .name_off = noff,
                            .hash = hash,
                            .val_a = val_a,
                            .val_b = val_b,
                            .batch_id = bid,
                            .name_len = (uint16_t)name_len,
                            .eff_kind = eff_kind,
                            .pad = 0u,
                            .def_hash = def_hash,
                        };
                        if (id >= 1u && id < 128u)
                        {
                            rec->ldef_kw_mask[id >> 6] |= UINT64_C(1) << (id & 63u);
                        }
                        wf_hdr_rec_mark_local_def_cold(eng, name, name_len, hash, noff);
                    }
                }
            }
        }
    }
}

static inline uint32_t wf_hdr_ino_hash(uint64_t dev, uint64_t ino)
{
    uint64_t h = (dev * UINT64_C(0x9e3779b97f4a7c15)) ^ (ino * UINT64_C(0xbf58476d1ce4e5b9));
    h ^= h >> 30;
    return (uint32_t)h & (BUSTER_WF_HR_INO_HT - 1u);
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_start_cold(WfEngine* eng, uint64_t dev, uint64_t ino, uint32_t dir_idx, uint32_t hdr_cache_base)
{
    bool done = false;
    if (!eng->batch_mode && eng->hdr_cache_enabled)
    {
        const WfIncFrame* const cf = &eng->inc_stack[eng->inc_depth];
        if (cf->file_path_len >= 2u)
        {
            const uint8_t* const fp = eng->src + cf->file_path_off;
            if (fp[cf->file_path_len - 2u] == '.' && fp[cf->file_path_len - 1u] == 'c')
            {
                done = true;
            }
        }
    }
    if (!done)
    {
        WfHdrReplayPool* const pool = wf_hdr_pool_ensure_cold(eng);
        if (!(pool == NULL || pool->var_count >= BUSTER_WF_HR_MAX_VARS || pool->rec_depth >= BUSTER_WF_HR_REC_STACK))
        {
            // Skip pushing a new recorder for multi-inclusion/X-macro headers (e.g. <bits/alltypes.h>) once variant cap is reached,
            // letting nested includes record directly into their parent recorder instead of aborting the parent on commit!
            // A header records at most 4 variants. A parent inlines its nested headers, so it depends on their state too: musl's
            // headers split into a variant per set of `__NEED_*`/`__DEFINED_*` macros already defined. With 32 variants a
            // header, 71% of musl's recorded variants were never replayed. On musl's 1,336-unit batch, 4 against 32/16 is 9.1%
            // faster in the given order and 11.6% in a shuffled one (2 reads 4.5%, 8 reads 8.4%), and Lua's batch is 1.5% faster
            // (#4961, measured on the 9700X).
            const uint32_t vcap = 4u;
            uint32_t slot = wf_hdr_ino_hash(dev, ino);
            for (uint32_t pr = 0u; pr < 64u; pr += 1u)
            {
                const WfHdrInoSlot* const s = &pool->ino_ht[slot];
                if (s->dev == 0u && s->ino == 0u) break;
                if (s->dev == dev && s->ino == ino)
                {
                    if (s->var_count >= vcap)
                    {
                        done = true;
                        break;
                    }
                    break;
                }
                slot = (slot + 1u) & (BUSTER_WF_HR_INO_HT - 1u);
            }
            if (!done)
            {
                WfHdrRecorder* const rec = &pool->rec_stack[pool->rec_depth++];
                wf_hdr_rec_clear_tables_cold(rec);
                rec->aborted = false;
                rec->dev = dev;
                rec->ino = ino;
                rec->dir_idx = dir_idx;
                rec->inc_depth = eng->inc_depth;
                rec->if_depth_base = eng->pp_if_depth;
                rec->hdr_cache_base = hdr_cache_base;
                rec->var_count_start = pool->var_count;
                rec->str_rec_start = pool->str_used;
                rec->compose = eng->hdr_compose && !eng->hdr_cache_enabled;
                rec->suspend_depth = 0u;
                rec->ip_count = 0u;
                eng->hdr_rec = rec;
                eng->hdr_rec_active = true;
            }
        }
    }
}

// A compositional recording reaches an #include in its header's own text: it keeps an include point and stops
// recording until the child is done, so the child's tokens, definitions and dependencies stay out of its variant.
BUSTER_WF_WARM_FE
static void wf_hdr_rec_note_include_cold(WfEngine* eng, uint64_t q, uint64_t next, bool is_next)
{
    WfHdrRecorder* const rec = eng->hdr_rec;
    if (eng->hdr_rec_active && rec != NULL && rec->compose && !rec->aborted && eng->inc_depth == rec->inc_depth)
    {
        const WfIncFrame* const fr = &eng->inc_stack[eng->inc_depth];
        const uint32_t base = rec->if_depth_base;
        const uint32_t rel = eng->pp_if_depth >= base ? eng->pp_if_depth - base : UINT32_MAX;
        if (rec->ip_count >= BUSTER_WF_HR_REC_MAX_IPS || rel > BUSTER_WF_HR_IP_IF_SNAP || next > UINT32_MAX ||
            fr->virt_file_off != fr->file_path_off || fr->virt_file_len != fr->file_path_len)
        {
            wf_hdr_rec_abort_cold(eng);
        }
        else
        {
            WfHdrIncPoint* const ip = &rec->ips[rec->ip_count++];
            memset(ip, 0, sizeof(*ip));
            ip->q = (uint32_t)q;
            ip->next = (uint32_t)next;
            ip->line_off = fr->line_off;
            ip->line_num = fr->line_num;
            ip->tok_end = rec->tok_count;
            ip->mac_end = rec->mac_count;
            ip->dep_end = rec->dep_count;
            ip->sym_end = rec->sym_count;
            ip->is_next = is_next ? 1u : 0u;
            ip->rel_if_depth = (uint8_t)rel;
            if (rel > 0u) memcpy(ip->if_snap, eng->pp_if_stack + base, rel);
            // A new segment: its dependencies and symbols are recorded again, since the child may change them.
            for (uint32_t i = 0u; i < rec->dep_count; i += 1u) rec->dep_ht[rec->dep_ht_dirty[i]] = 0u;
            for (uint32_t i = 0u; i < rec->sym_count; i += 1u) rec->sym_ht[rec->sym_ht_dirty[i]] = 0u;
            rec->suspend_depth = eng->inc_depth + 1u;
            eng->hdr_rec_active = false;
        }
    }
}

// The innermost recording, suspended for a child, resumes once the child is done: no frame of it is left above the
// header's and no replay of it is pending.
static inline void wf_hdr_rec_resume_check(WfEngine* eng)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    if (pool != NULL && pool->rec_depth > 0u)
    {
        WfHdrRecorder* const rec = &pool->rec_stack[pool->rec_depth - 1u];
        if (rec->suspend_depth != 0u && eng->inc_depth < rec->suspend_depth && eng->hdr_replay_var == NULL)
        {
            rec->suspend_depth = 0u;
            eng->hdr_rec = rec;
            eng->hdr_rec_active = !rec->aborted;
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_capture_tokens_cold(WfEngine* eng, uint32_t start_idx, uint32_t end_idx)
{
    bool done = false;
    if (!(!eng->hdr_rec_active || eng->hdr_pool == NULL || eng->hdr_rec == NULL || end_idx <= start_idx))
    {
        WfHdrReplayPool* const pool = eng->hdr_pool;
        WfHdrRecorder* const rec = eng->hdr_rec;
        if (!rec->aborted)
        {
            const uint32_t add_n = end_idx - start_idx;
            const uint32_t tc = rec->tok_count;
            if (tc + add_n > BUSTER_WF_HR_REC_MAX_TOKS)
            {
                wf_hdr_rec_abort_cold(eng);
            }
            else
            {
                const WfTile* const tile = eng->tile;
                const uint8_t* const tk = tile->kind + start_idx;
                const uint32_t* const td = tile->data + start_idx;

                memcpy(rec->tok_kind + tc, tk, add_n);
                memcpy(rec->tok_data + tc, td, (size_t)add_n * sizeof(uint32_t));
                uint32_t* const rtd = rec->tok_data + tc;

                const __m512i v_ident = _mm512_set1_epi8((char)WF_TOK_IDENT);
                const __m512i v_str = _mm512_set1_epi8((char)WF_TOK_STR);
                const __m512i v_i64 = _mm512_set1_epi8((char)WF_TOK_INT64);
                const __m512i v_f64 = _mm512_set1_epi8((char)WF_TOK_FLOAT);
                const __m512i v_kw_lo = _mm512_set1_epi8((char)WF_TOK_KW_FIRST);
                const __m512i v_kw_hi = _mm512_set1_epi8((char)WF_TOK_KW_LAST);
                const __m512i v_bad = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
                const uint64_t kw_skip0 = rec->ldef_kw_mask[0] | eng->is_macro_bits[0];
                const uint64_t kw_skip1 = rec->ldef_kw_mask[1] | eng->is_macro_bits[1];

                uint32_t rel = 0u;
                while (!done && rel < add_n)
                {
                    __m512i vk;
                    if (rel + 64u <= add_n)
                    {
                        vk = _mm512_loadu_si512((const void*)(tk + rel));
                    }
                    else
                    {
                        const __mmask64 tail_m = (UINT64_C(1) << (add_n - rel)) - 1u;
                        vk = _mm512_maskz_loadu_epi8(tail_m, (const void*)(tk + rel));
                    }

                    if (__builtin_expect(_mm512_cmpge_epu8_mask(vk, v_bad) != 0u, 0))
                    {
                        wf_hdr_rec_abort_cold(eng);
                        done = true;
                        break;
                    }

                    uint64_t m_kw = (uint64_t)(_mm512_cmpge_epu8_mask(vk, v_kw_lo) & _mm512_cmple_epu8_mask(vk, v_kw_hi));
                    while (m_kw != 0u)
                    {
                        const uint32_t b = (uint32_t)__builtin_ctzll(m_kw);
                        m_kw &= m_kw - 1u;
                        const uint32_t d = td[rel + b];
                        if (__builtin_expect(d >= 1u && d < 128u, 1))
                        {
                            const uint64_t bit = UINT64_C(1) << (d & 63u);
                            const uint32_t w = d >> 6;
                            const uint64_t sk = w == 0u ? kw_skip0 : kw_skip1;
                            if ((sk & bit) == 0u) rec->used_kw_mask[w] |= bit;
                        }
                        else
                        {
                            wf_hdr_rec_abort_cold(eng);
                            done = true;
                            break;
                        }
                    }
                    if (!done)
                    {
                        uint64_t m_id = (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_ident);
                        while (!done && m_id != 0u)
                        {
                            const uint32_t b = (uint32_t)__builtin_ctzll(m_id);
                            m_id &= m_id - 1u;
                            const uint32_t idx = rel + b;
                            const uint32_t d = td[idx];
                            if (__builtin_expect(d == 0u || d >= BUSTER_WF_MAX_IDENTS, 0))
                            {
                                wf_hdr_rec_abort_cold(eng);
                                done = true;
                                break;
                            }
                            uint32_t slot = (d * UINT32_C(0x9e3779b1)) >> 20;
                            uint32_t sidx = UINT32_MAX;
                            for (uint32_t pr = 0u; pr < 64u; pr += 1u)
                            {
                                const uint16_t e = rec->sym_ht[slot];
                                if (e == 0u)
                                {
                                    if (rec->sym_count >= BUSTER_WF_HR_REC_MAX_SYMS)
                                    {
                                        wf_hdr_rec_abort_cold(eng);
                                        done = true;
                                        break;
                                    }
                                    const uint8_t* const nm = eng->str_pool + eng->ident_str_off[d];
                                    const uint32_t nl = (uint32_t)eng->ident_str_len[d];
                                    const uint32_t noff = wf_hdr_pool_add_str(pool, nm, nl);
                                    if (noff == 0u)
                                    {
                                        wf_hdr_rec_abort_cold(eng);
                                        done = true;
                                        break;
                                    }
                                    const uint32_t h = nl <= 24u ? wf_hash_24_u32(nm, nl) : wf_hash_long(nm, nl);
                                    const bool in_ldef = wf_hdr_rec_is_local_def(pool, rec, nm, nl, h);
                                    const bool cur_mac = (((eng->is_macro_bits[d >> 6] >> (d & 63u)) & 1u) != 0u);
                                    sidx = rec->sym_count++;
                                    rec->syms[sidx] = (WfHdrSym){
                                        .name_off = noff,
                                        .hash = h,
                                        .batch_id = eng->batch_ident_persist ? d : 0u,
                                        .name_len = (uint16_t)nl,
                                        .must_not_be_macro = (uint8_t)((!in_ldef && !cur_mac) ? 1u : 0u),
                                        .pad = 0u,
                                    };
                                    rec->sym_ident_ids[sidx] = d;
                                    rec->sym_ht[slot] = (uint16_t)(sidx + 1u);
                                    rec->sym_ht_dirty[sidx] = (uint16_t)slot;
                                    break;
                                }
                                if (rec->sym_ident_ids[(uint32_t)e - 1u] == d)
                                {
                                    sidx = (uint32_t)e - 1u;
                                    break;
                                }
                                slot = (slot + 1u) & 4095u;
                            }
                            if (!done)
                            {
                                if (__builtin_expect(sidx == UINT32_MAX, 0))
                                {
                                    wf_hdr_rec_abort_cold(eng);
                                    done = true;
                                    break;
                                }
                                rtd[idx] = sidx;
                            }
                        }
                        if (!done)
                        {
                            uint64_t m_lit = (uint64_t)(_mm512_cmpeq_epi8_mask(vk, v_str) |
                                                        _mm512_cmpeq_epi8_mask(vk, v_i64) |
                                                        _mm512_cmpeq_epi8_mask(vk, v_f64));
                            while (__builtin_expect(m_lit != 0u, 0))
                            {
                                const uint32_t b = (uint32_t)__builtin_ctzll(m_lit);
                                m_lit &= m_lit - 1u;
                                const uint32_t idx = rel + b;
                                const uint8_t k = tk[idx];
                                const uint32_t d = td[idx];
                                if (k == WF_TOK_INT64)
                                {
                                    if (d >= eng->i64_count || rec->i64_count >= BUSTER_WF_HR_REC_MAX_LITS)
                                    {
                                        wf_hdr_rec_abort_cold(eng);
                                        done = true;
                                        break;
                                    }
                                    const uint32_t li = rec->i64_count++;
                                    rec->i64s[li] = (WfHdrI64Lit){ .val = eng->i64_pool[d], .ty = eng->i64_type[d], .is_ll = eng->i64_is_ll[d] };
                                    rtd[idx] = li;
                                }
                                else if (k == WF_TOK_FLOAT)
                                {
                                    if (d >= eng->f64_count || rec->f64_count >= BUSTER_WF_HR_REC_MAX_LITS)
                                    {
                                        wf_hdr_rec_abort_cold(eng);
                                        done = true;
                                        break;
                                    }
                                    const uint32_t fi = rec->f64_count++;
                                    rec->f64s[fi] = (WfHdrF64Lit){ .bits = eng->f64_pool[d], .is_f32 = eng->f64_is_f32[d] };
                                    rec->has_float = true;
                                    rtd[idx] = fi;
                                }
                                else
                                {
                                    uint32_t sd = d;
                                    if (sd < BUSTER_WF_VFS_ARENA_BASE)
                                    {
                                        const uint64_t send = wf_scan_string(eng->src, (uint64_t)sd, eng->src_arena_cap);
                                        const uint32_t slen = send > (uint64_t)sd ? (uint32_t)(send - (uint64_t)sd) : 0u;
                                        sd = slen > 0u ? wf_vfs_arena_copy_str_cold(eng, eng->src + sd, slen) : 0u;
                                        if (sd < BUSTER_WF_VFS_ARENA_BASE)
                                        {
                                            wf_hdr_rec_abort_cold(eng);
                                            done = true;
                                            break;
                                        }
                                    }
                                    rtd[idx] = sd;
                                }
                            }
                            if (!done)
                            {
                                rel += 64u;
                            }
                        }
                    }
                }
                if (!done)
                {
                    rec->tok_count = tc + add_n;
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_merge_variant_cold(
    WfEngine* eng, const WfHdrVariant* rv, const uint32_t* sym_ident_ids, const uint64_t child_ldef_kw[2])
{
    bool done = false;
    if (!(!eng->hdr_rec_active || eng->hdr_pool == NULL || eng->hdr_rec == NULL))
    {
        WfHdrReplayPool* const pool = eng->hdr_pool;
        WfHdrRecorder* const rec = eng->hdr_rec;
        if (!rec->aborted)
        {
            if (rec->tok_count + rv->tok_count > BUSTER_WF_HR_REC_MAX_TOKS ||
                rec->mac_count + rv->mac_count > BUSTER_WF_HR_REC_MAX_MACS ||
                rec->i64_count + rv->i64_count > BUSTER_WF_HR_REC_MAX_LITS ||
                rec->f64_count + rv->f64_count > BUSTER_WF_HR_REC_MAX_LITS)
            {
                wf_hdr_rec_abort_cold(eng);
            }
            else
            {
                // 1. Propagate external keyword & #include_next dependencies (filtered by parent's prior local defs):
                rec->used_kw_mask[0] |= rv->used_kw_mask[0] & ~rec->ldef_kw_mask[0];
                rec->used_kw_mask[1] |= rv->used_kw_mask[1] & ~rec->ldef_kw_mask[1];
                if (rv->used_inc_next != 0u) rec->used_inc_next = true;

                // 2. Propagate child macro dependencies BEFORE merging child macro definitions into parent ldef:
                const WfHdrDep* const deps = pool->deps + rv->dep_start;
                for (uint32_t di = 0u; di < rv->dep_count; di += 1u)
                {
                    const WfHdrDep* const d = &deps[di];
                    wf_hdr_rec_dep_cold(eng, pool->strs + d->name_off, d->name_len, d->hash, d->kind, d->def_hash);
                    if (rec->aborted)
                    {
                        done = true;
                        break;
                    }
                }
                if (!done)
                {
                    // 3. Merge child symbol table into parent rec->syms[] (building child_si -> parent_sidx map):
                    uint32_t sym_map[BUSTER_WF_HR_REC_MAX_SYMS];
                    const WfHdrSym* const syms = pool->syms + rv->sym_start;
                    for (uint32_t si = 0u; !done && si < rv->sym_count; si += 1u)
                    {
                        const uint32_t d = sym_ident_ids[si];
                        if (__builtin_expect(d == 0u || d >= BUSTER_WF_MAX_IDENTS, 0))
                        {
                            wf_hdr_rec_abort_cold(eng);
                            done = true;
                            break;
                        }
                        uint32_t slot = (d * UINT32_C(0x9e3779b1)) >> 20;
                        uint32_t sidx = UINT32_MAX;
                        for (uint32_t pr = 0u; pr < 64u; pr += 1u)
                        {
                            const uint16_t e = rec->sym_ht[slot];
                            if (e == 0u)
                            {
                                if (rec->sym_count >= BUSTER_WF_HR_REC_MAX_SYMS)
                                {
                                    wf_hdr_rec_abort_cold(eng);
                                    done = true;
                                    break;
                                }
                                const WfHdrSym* const s = &syms[si];
                                const bool in_ldef = wf_hdr_rec_is_local_def(pool, rec, pool->strs + s->name_off, s->name_len, s->hash);
                                sidx = rec->sym_count++;
                                rec->syms[sidx] = (WfHdrSym){
                                    .name_off = s->name_off,
                                    .hash = s->hash,
                                    .batch_id = eng->batch_ident_persist ? d : 0u,
                                    .name_len = s->name_len,
                                    .must_not_be_macro = (uint8_t)((s->must_not_be_macro != 0u && !in_ldef) ? 1u : 0u),
                                    .pad = 0u,
                                };
                                rec->sym_ident_ids[sidx] = d;
                                rec->sym_ht[slot] = (uint16_t)(sidx + 1u);
                                rec->sym_ht_dirty[sidx] = (uint16_t)slot;
                                break;
                            }
                            if (rec->sym_ident_ids[(uint32_t)e - 1u] == d)
                            {
                                sidx = (uint32_t)e - 1u;
                                break;
                            }
                            slot = (slot + 1u) & 4095u;
                        }
                        if (!done)
                        {
                            if (__builtin_expect(sidx == UINT32_MAX, 0))
                            {
                                wf_hdr_rec_abort_cold(eng);
                                done = true;
                                break;
                            }
                            sym_map[si] = sidx;
                        }
                    }
                    if (!done)
                    {
                        // 4. Copy child literals & AVX-512 remap child tokens into parent rec->tok_*[tc..):
                        const uint32_t i64_base = rec->i64_count;
                        if (rv->i64_count > 0u)
                        {
                            memcpy(rec->i64s + i64_base, pool->i64s + rv->i64_start, (size_t)rv->i64_count * sizeof(WfHdrI64Lit));
                            rec->i64_count += rv->i64_count;
                        }
                        const uint32_t f64_base = rec->f64_count;
                        if (rv->f64_count > 0u)
                        {
                            memcpy(rec->f64s + f64_base, pool->f64s + rv->f64_start, (size_t)rv->f64_count * sizeof(WfHdrF64Lit));
                            rec->f64_count += rv->f64_count;
                        }
                        if (rv->has_float != 0u) rec->has_float = true;

                        const uint32_t nt = rv->tok_count;
                        if (nt > 0u)
                        {
                            const uint32_t tc = rec->tok_count;
                            const uint8_t* const vk = pool->tok_kind + rv->tok_start;
                            const uint32_t* const vd = pool->tok_data + rv->tok_start;
                            memcpy(rec->tok_kind + tc, vk, nt);
                            memcpy(rec->tok_data + tc, vd, (size_t)nt * sizeof(uint32_t));
                            uint32_t* const rtd = rec->tok_data + tc;

                            const __m512i v_ident = _mm512_set1_epi8((char)WF_TOK_IDENT);
                            const __m512i v_i64 = _mm512_set1_epi8((char)WF_TOK_INT64);
                            const __m512i v_f64 = _mm512_set1_epi8((char)WF_TOK_FLOAT);
                            uint32_t rel = 0u;
                            while (rel < nt)
                            {
                                __m512i vkv;
                                if (rel + 64u <= nt)
                                {
                                    vkv = _mm512_loadu_si512((const void*)(vk + rel));
                                }
                                else
                                {
                                    const __mmask64 tm = (UINT64_C(1) << (nt - rel)) - 1u;
                                    vkv = _mm512_maskz_loadu_epi8(tm, (const void*)(vk + rel));
                                }
                                uint64_t m_id = (uint64_t)_mm512_cmpeq_epi8_mask(vkv, v_ident);
                                while (m_id != 0u)
                                {
                                    const uint32_t b = (uint32_t)__builtin_ctzll(m_id);
                                    m_id &= m_id - 1u;
                                    rtd[rel + b] = sym_map[vd[rel + b]];
                                }
                                uint64_t m_i64 = (uint64_t)_mm512_cmpeq_epi8_mask(vkv, v_i64);
                                while (__builtin_expect(m_i64 != 0u, 0))
                                {
                                    const uint32_t b = (uint32_t)__builtin_ctzll(m_i64);
                                    m_i64 &= m_i64 - 1u;
                                    rtd[rel + b] = i64_base + vd[rel + b];
                                }
                                uint64_t m_f64 = (uint64_t)_mm512_cmpeq_epi8_mask(vkv, v_f64);
                                while (__builtin_expect(m_f64 != 0u, 0))
                                {
                                    const uint32_t b = (uint32_t)__builtin_ctzll(m_f64);
                                    m_f64 &= m_f64 - 1u;
                                    rtd[rel + b] = f64_base + vd[rel + b];
                                }
                                rel += 64u;
                            }
                            rec->tok_count = tc + nt;
                        }

                        // 5. Merge child macro #define/#undef effects into parent rec->macs[] + rec->ldef:
                        const WfHdrMacEff* const macs = pool->macs + rv->mac_start;
                        for (uint32_t mi = 0u; mi < rv->mac_count; mi += 1u)
                        {
                            const WfHdrMacEff* const me = &macs[mi];
                            WfHdrMacEff copy = *me;
                            if (eng->batch_ident_persist && (rv->batch_epoch != eng->batch_ident_epoch || copy.batch_id == 0u))
                            {
                                copy.batch_id = wf_intern_len_hash(eng, pool->strs + copy.name_off, copy.name_len, copy.hash);
                            }
                            rec->macs[rec->mac_count++] = copy;
                            wf_hdr_rec_mark_local_def_cold(eng, pool->strs + me->name_off, me->name_len, me->hash, me->name_off);
                            if (rec->aborted)
                            {
                                done = true;
                                break;
                            }
                        }
                        if (!done)
                        {
                            rec->ldef_kw_mask[0] |= child_ldef_kw[0];
                            rec->ldef_kw_mask[1] |= child_ldef_kw[1];
                        }
                    }
                }
            }
        }
    }
}

#define BUSTER_WF_HR_DISK_MAGIC UINT64_C(0x5746484452433033)
#define BUSTER_WF_HR_DISK_MAX_FILES 128u
#define BUSTER_WF_HR_DISK_MAX_RECS 4u
#define BUSTER_WF_HR_DISK_MAX_BYTES (2u << 20)

typedef struct WfHdrDiskFile WfHdrDiskFile;
struct WfHdrDiskFile
{
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    uint64_t mtime_sec;
    uint64_t mtime_nsec;
    uint32_t path_off;
    uint32_t path_len;
    uint8_t pragma_once;
    uint8_t pad[7];
};

typedef struct WfHdrDiskHdr WfHdrDiskHdr;
struct WfHdrDiskHdr
{
    uint64_t magic;
    uint64_t dev;
    uint64_t ino;
    uint64_t used_kw_mask[2];
    uint32_t dir_idx;
    uint32_t tok_count;
    uint32_t dep_count;
    uint32_t sym_count;
    uint32_t mac_count;
    uint32_t i64_count;
    uint32_t f64_count;
    uint32_t file_count;
    uint32_t str_bytes;
    uint32_t path_bytes;
    uint32_t payload_bytes;
    uint8_t has_float;
    uint8_t used_inc_next;
    uint8_t pad[2];
};

BUSTER_WF_COLD
static void wf_hdr_disk_save_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t hc_start, uint32_t hc_end)
{
    bool done = false;
    if (!(!eng->hdr_cache_enabled || eng->hdr_cache_dir == NULL || eng->hdr_cache_dir[0] == '\0' || eng->hdr_pool == NULL))
    {
        const WfHdrReplayPool* const pool = eng->hdr_pool;

        // 1. Collect root header + all transitive subheaders touched during this recording and stat() each for freshness.
        WfHdrDiskFile files[BUSTER_WF_HR_DISK_MAX_FILES];
        uint8_t paths[16384];
        uint32_t n_files = 0u;
        uint32_t path_used = 0u;

        uint32_t idxs[BUSTER_WF_HR_DISK_MAX_FILES];
        uint32_t n_idxs = 0u;
        bool have_root = false;
        for (uint32_t hi = hc_start; hi < hc_end && n_idxs < BUSTER_WF_HR_DISK_MAX_FILES; hi += 1u)
        {
            const WfHdrCacheEntry* const ce = &eng->hdr_cache[hi];
            if (ce->dev == v->dev && ce->ino == v->ino) have_root = true;
            idxs[n_idxs++] = hi;
        }
        if (!have_root)
        {
            for (uint32_t hi = 0u; hi < eng->hdr_cache_count && n_idxs < BUSTER_WF_HR_DISK_MAX_FILES; hi += 1u)
            {
                if (eng->hdr_cache[hi].dev == v->dev && eng->hdr_cache[hi].ino == v->ino)
                {
                    idxs[n_idxs++] = hi;
                    have_root = true;
                    break;
                }
            }
        }
        if (!(!have_root || n_idxs == 0u))
        {
            for (uint32_t ii = 0u; ii < n_idxs; ii += 1u)
            {
                const WfHdrCacheEntry* const ce = &eng->hdr_cache[idxs[ii]];
                if (ce->path_off == 0u || ce->path_len == 0u || ce->path_len >= 1024u)
                {
                    done = true;
                    break;
                }
                const char* const pstr = (const char*)(eng->src_arena + ce->path_off);
                struct stat st;
                if (stat(pstr, &st) != 0 || st.st_size < 0)
                {
                    done = true;
                    break;
                }
                if ((uint64_t)st.st_dev != ce->dev || (uint64_t)st.st_ino != ce->ino)
                {
                    done = true;
                    break;
                }
                if (path_used + ce->path_len + 1u > sizeof(paths))
                {
                    done = true;
                    break;
                }
                const uint32_t poff = path_used;
                memcpy(paths + poff, pstr, ce->path_len);
                paths[poff + ce->path_len] = '\0';
                path_used += ce->path_len + 1u;
                files[n_files++] = (WfHdrDiskFile){
                    .dev = ce->dev,
                    .ino = ce->ino,
                    .size = (uint64_t)st.st_size,
                    .mtime_sec = (uint64_t)st.st_mtim.tv_sec,
                    .mtime_nsec = (uint64_t)st.st_mtim.tv_nsec,
                    .path_off = poff,
                    .path_len = ce->path_len,
                    .pragma_once = ce->pragma_once ? 1u : 0u,
                    .pad = { 0 },
                };
            }
            if (!done)
            {
                // 2. Measure string blob & raw VFS payload blob (eff_kind==3 lazy macro bodies + WF_TOK_STR literals).
                uint32_t str_bytes = 0u;
                const WfHdrDep* const src_deps = pool->deps + v->dep_start;
                const WfHdrSym* const src_syms = pool->syms + v->sym_start;
                const WfHdrMacEff* const src_macs = pool->macs + v->mac_start;
                for (uint32_t i = 0u; i < v->dep_count; i += 1u) str_bytes += (uint32_t)src_deps[i].name_len + 1u;
                for (uint32_t i = 0u; i < v->sym_count; i += 1u) str_bytes += (uint32_t)src_syms[i].name_len + 1u;
                for (uint32_t i = 0u; i < v->mac_count; i += 1u) str_bytes += (uint32_t)src_macs[i].name_len + 1u;

                uint32_t payload_bytes = 0u;
                const uint8_t* const src_tk = pool->tok_kind + v->tok_start;
                const uint32_t* const src_td = pool->tok_data + v->tok_start;
                for (uint32_t i = 0u; i < v->tok_count; i += 1u)
                {
                    if (src_tk[i] == WF_TOK_STR)
                    {
                        const uint32_t sd = src_td[i];
                        if (sd < BUSTER_WF_VFS_ARENA_BASE)
                        {
                            done = true;
                            break;
                        }
                        const uint64_t send = wf_scan_string(eng->src, (uint64_t)sd, eng->src_arena_cap);
                        if (send <= (uint64_t)sd)
                        {
                            done = true;
                            break;
                        }
                        payload_bytes += (uint32_t)(send - (uint64_t)sd) + 1u;
                    }
                }
                if (!done)
                {
                    for (uint32_t i = 0u; i < v->mac_count; i += 1u)
                    {
                        if (src_macs[i].eff_kind == 3u)
                        {
                            if (src_macs[i].val_a < BUSTER_WF_VFS_ARENA_BASE)
                            {
                                done = true;
                                break;
                            }
                            payload_bytes += src_macs[i].val_b + 1u;
                        }
                    }
                    if (!done)
                    {
                        const size_t rec_bytes =
                            sizeof(WfHdrDiskHdr) +
                            (size_t)n_files * sizeof(WfHdrDiskFile) +
                            (size_t)path_used +
                            (size_t)v->tok_count +
                            (size_t)v->tok_count * sizeof(uint32_t) +
                            (size_t)v->dep_count * sizeof(WfHdrDep) +
                            (size_t)v->sym_count * sizeof(WfHdrSym) +
                            (size_t)v->mac_count * sizeof(WfHdrMacEff) +
                            (size_t)v->i64_count * sizeof(WfHdrI64Lit) +
                            (size_t)v->f64_count * sizeof(WfHdrF64Lit) +
                            (size_t)str_bytes +
                            (size_t)payload_bytes;
                        if (rec_bytes <= (1u << 20))
                        {
                            // 3. Serialize single record into contiguous flat buffer.
                            uint8_t* const buf = (uint8_t*)malloc(rec_bytes);
                            if (buf != NULL)
                            {
                                const WfHdrDiskHdr dh = {
                                    .magic = BUSTER_WF_HR_DISK_MAGIC,
                                    .dev = v->dev,
                                    .ino = v->ino,
                                    .used_kw_mask = { v->used_kw_mask[0], v->used_kw_mask[1] },
                                    .dir_idx = v->dir_idx,
                                    .tok_count = v->tok_count,
                                    .dep_count = v->dep_count,
                                    .sym_count = v->sym_count,
                                    .mac_count = v->mac_count,
                                    .i64_count = v->i64_count,
                                    .f64_count = v->f64_count,
                                    .file_count = n_files,
                                    .str_bytes = str_bytes,
                                    .path_bytes = path_used,
                                    .payload_bytes = payload_bytes,
                                    .has_float = v->has_float,
                                    .used_inc_next = v->used_inc_next,
                                    .pad = { 0 },
                                };
                                size_t off = 0u;
                                memcpy(buf + off, &dh, sizeof(dh));
                                off += sizeof(dh);
                                memcpy(buf + off, files, (size_t)n_files * sizeof(WfHdrDiskFile));
                                off += (size_t)n_files * sizeof(WfHdrDiskFile);
                                memcpy(buf + off, paths, (size_t)path_used);
                                off += (size_t)path_used;
                                if (v->tok_count > 0u)
                                {
                                    memcpy(buf + off, src_tk, v->tok_count); off += v->tok_count;
                                }
                                const size_t td_off = off;
                                off += (size_t)v->tok_count * sizeof(uint32_t);
                                const size_t dep_off = off;
                                off += (size_t)v->dep_count * sizeof(WfHdrDep);
                                const size_t sym_off = off;
                                off += (size_t)v->sym_count * sizeof(WfHdrSym);
                                const size_t mac_off = off;
                                off += (size_t)v->mac_count * sizeof(WfHdrMacEff);
                                if (v->i64_count > 0u)
                                {
                                    memcpy(buf + off, pool->i64s + v->i64_start, (size_t)v->i64_count * sizeof(WfHdrI64Lit));
                                    off += (size_t)v->i64_count * sizeof(WfHdrI64Lit);
                                }
                                if (v->f64_count > 0u)
                                {
                                    memcpy(buf + off, pool->f64s + v->f64_start, (size_t)v->f64_count * sizeof(WfHdrF64Lit));
                                    off += (size_t)v->f64_count * sizeof(WfHdrF64Lit);
                                }
                                uint8_t* const dst_strs = buf + off;
                                off += (size_t)str_bytes;
                                uint8_t* const dst_pay = buf + off;

                                uint32_t so = 0u;
                                uint32_t po = 0u;
                                for (uint32_t i = 0u; i < v->tok_count; i += 1u)
                                {
                                    uint32_t d = src_td[i];
                                    if (src_tk[i] == WF_TOK_STR)
                                    {
                                        const uint64_t send = wf_scan_string(eng->src, (uint64_t)d, eng->src_arena_cap);
                                        const uint32_t sl = (uint32_t)(send - (uint64_t)d);
                                        memcpy(dst_pay + po, eng->src + d, sl);
                                        dst_pay[po + sl] = '\0';
                                        d = po;
                                        po += sl + 1u;
                                    }
                                    memcpy(buf + td_off + (size_t)i * sizeof(uint32_t), &d, sizeof(uint32_t));
                                }
                                for (uint32_t i = 0u; i < v->dep_count; i += 1u)
                                {
                                    WfHdrDep d = src_deps[i];
                                    memcpy(dst_strs + so, pool->strs + d.name_off, d.name_len);
                                    dst_strs[so + d.name_len] = '\0';
                                    d.name_off = so;
                                    so += (uint32_t)d.name_len + 1u;
                                    memcpy(buf + dep_off + (size_t)i * sizeof(WfHdrDep), &d, sizeof(WfHdrDep));
                                }
                                for (uint32_t i = 0u; i < v->sym_count; i += 1u)
                                {
                                    WfHdrSym s = src_syms[i];
                                    memcpy(dst_strs + so, pool->strs + s.name_off, s.name_len);
                                    dst_strs[so + s.name_len] = '\0';
                                    s.name_off = so;
                                    so += (uint32_t)s.name_len + 1u;
                                    memcpy(buf + sym_off + (size_t)i * sizeof(WfHdrSym), &s, sizeof(WfHdrSym));
                                }
                                for (uint32_t i = 0u; i < v->mac_count; i += 1u)
                                {
                                    WfHdrMacEff m = src_macs[i];
                                    memcpy(dst_strs + so, pool->strs + m.name_off, m.name_len);
                                    dst_strs[so + m.name_len] = '\0';
                                    m.name_off = so;
                                    so += (uint32_t)m.name_len + 1u;
                                    if (m.eff_kind == 3u)
                                    {
                                        memcpy(dst_pay + po, eng->src + m.val_a, m.val_b);
                                        dst_pay[po + m.val_b] = '\n';
                                        m.val_a = po;
                                        po += m.val_b + 1u;
                                    }
                                    memcpy(buf + mac_off + (size_t)i * sizeof(WfHdrMacEff), &m, sizeof(WfHdrMacEff));
                                }

                                // 4. Atomically write (or append up to 4 variants) to <dir>/wf_hdr_v1_<dev>_<ino>.bin.
                                (void)mkdir(eng->hdr_cache_dir, 0755);
                                char final_path[1024];
                                char tmp_path[1088];
                                const int fn = snprintf(final_path, sizeof(final_path), "%s/wf_hdr_v1_%llx_%llx.bin",
                                                        eng->hdr_cache_dir, (unsigned long long)v->dev, (unsigned long long)v->ino);
                                if (fn <= 0 || (size_t)fn >= sizeof(final_path))
                                {
                                    free(buf);
                                }
                                else
                                {
                                    const int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", final_path, (long)getpid());
                                    if (tn <= 0 || (size_t)tn >= sizeof(tmp_path))
                                    {
                                        free(buf);
                                    }
                                    else
                                    {
                                        uint8_t* prev_buf = NULL;
                                        size_t prev_sz = 0u;
                                        const int rfd = open(final_path, O_RDONLY);
                                        if (rfd >= 0)
                                        {
                                            struct stat pst;
                                            if (fstat(rfd, &pst) == 0 && pst.st_size > 0 && (size_t)pst.st_size + rec_bytes <= BUSTER_WF_HR_DISK_MAX_BYTES)
                                            {
                                                prev_buf = (uint8_t*)malloc((size_t)pst.st_size);
                                                if (prev_buf != NULL)
                                                {
                                                    size_t got = 0u;
                                                    while (got < (size_t)pst.st_size)
                                                    {
                                                        const ssize_t r = read(rfd, prev_buf + got, (size_t)pst.st_size - got);
                                                        if (r <= 0) break;
                                                        got += (size_t)r;
                                                    }
                                                    if (got == (size_t)pst.st_size)
                                                    {
                                                        // Count existing records; drop append if already >= BUSTER_WF_HR_DISK_MAX_RECS - 1.
                                                        uint32_t nrec = 0u;
                                                        size_t roff = 0u;
                                                        bool valid_prev = true;
                                                        while (roff + sizeof(WfHdrDiskHdr) <= got)
                                                        {
                                                            WfHdrDiskHdr ph;
                                                            memcpy(&ph, prev_buf + roff, sizeof(ph));
                                                            if (ph.magic != BUSTER_WF_HR_DISK_MAGIC || ph.dev != v->dev || ph.ino != v->ino)
                                                            {
                                                                valid_prev = false;
                                                                break;
                                                            }
                                                            const size_t rsz = sizeof(WfHdrDiskHdr) +
                                                                               (size_t)ph.file_count * sizeof(WfHdrDiskFile) +
                                                                               (size_t)ph.path_bytes +
                                                                               (size_t)ph.tok_count * 6u +
                                                                               (size_t)ph.dep_count * sizeof(WfHdrDep) +
                                                                               (size_t)ph.sym_count * sizeof(WfHdrSym) +
                                                                               (size_t)ph.mac_count * sizeof(WfHdrMacEff) +
                                                                               (size_t)ph.i64_count * sizeof(WfHdrI64Lit) +
                                                                               (size_t)ph.f64_count * sizeof(WfHdrF64Lit) +
                                                                               (size_t)ph.str_bytes +
                                                                               (size_t)ph.payload_bytes;
                                                            if (roff + rsz > got) { valid_prev = false; break; }
                                                            roff += rsz;
                                                            nrec += 1u;
                                                        }
                                                        if (valid_prev && roff == got && nrec < BUSTER_WF_HR_DISK_MAX_RECS)
                                                        {
                                                            prev_sz = got;
                                                        }
                                                    }
                                                }
                                            }
                                            (void)close(rfd);
                                        }

                                        const int wfd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                                        if (wfd >= 0)
                                        {
                                            bool ok_w = true;
                                            if (prev_buf != NULL && prev_sz > 0u)
                                            {
                                                size_t wr = 0u;
                                                while (wr < prev_sz)
                                                {
                                                    const ssize_t w = write(wfd, prev_buf + wr, prev_sz - wr);
                                                    if (w <= 0) { ok_w = false; break; }
                                                    wr += (size_t)w;
                                                }
                                            }
                                            if (ok_w)
                                            {
                                                size_t wr = 0u;
                                                while (wr < rec_bytes)
                                                {
                                                    const ssize_t w = write(wfd, buf + wr, rec_bytes - wr);
                                                    if (w <= 0) { ok_w = false; break; }
                                                    wr += (size_t)w;
                                                }
                                            }
                                            (void)close(wfd);
                                            if (ok_w)
                                            {
                                                if (rename(tmp_path, final_path) != 0) (void)unlink(tmp_path);
                                            }
                                            else
                                            {
                                                (void)unlink(tmp_path);
                                            }
                                        }
                                        if (prev_buf != NULL) free(prev_buf);
                                        free(buf);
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

BUSTER_WF_COLD
static void wf_hdr_disk_load_cold(WfEngine* eng, uint64_t dev, uint64_t ino)
{
    bool done = false;
    if (!(!eng->hdr_cache_enabled || eng->hdr_cache_dir == NULL || eng->hdr_cache_dir[0] == '\0'))
    {
        WfHdrReplayPool* const pool = wf_hdr_pool_ensure_cold(eng);
        if (pool != NULL)
        {
            uint32_t slot = wf_hdr_ino_hash(dev, ino);
            WfHdrInoSlot* target = NULL;
            for (uint32_t pr = 0u; pr < 64u; pr += 1u)
            {
                WfHdrInoSlot* const s = &pool->ino_ht[slot];
                if ((s->dev == 0u && s->ino == 0u) || (s->dev == dev && s->ino == ino))
                {
                    target = s;
                    break;
                }
                slot = (slot + 1u) & (BUSTER_WF_HR_INO_HT - 1u);
            }
            if (!(target == NULL || target->disk_loaded != 0u))
            {
                target->dev = dev;
                target->ino = ino;
                target->disk_loaded = 1u;

                char path[1024];
                const int fn = snprintf(path, sizeof(path), "%s/wf_hdr_v1_%llx_%llx.bin",
                                        eng->hdr_cache_dir, (unsigned long long)dev, (unsigned long long)ino);
                if (!(fn <= 0 || (size_t)fn >= sizeof(path)))
                {
                    const int fd = open(path, O_RDONLY);
                    if (fd >= 0)
                    {
                        struct stat st;
                        if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(WfHdrDiskHdr) || (size_t)st.st_size > BUSTER_WF_HR_DISK_MAX_BYTES)
                        {
                            (void)close(fd);
                        }
                        else
                        {
                            const size_t fsz = (size_t)st.st_size;
                            uint8_t sbuf[65536];
                            uint8_t* heap_buf = NULL;
                            uint8_t* fbuf = sbuf;
                            if (fsz > sizeof(sbuf))
                            {
                                heap_buf = (uint8_t*)malloc(fsz);
                                if (heap_buf == NULL)
                                {
                                    (void)close(fd);
                                    done = true;
                                }
                                else
                                {
                                    fbuf = heap_buf;
                                }
                            }
                            if (!done)
                            {
                                size_t got = 0u;
                                while (got < fsz)
                                {
                                    const ssize_t r = read(fd, fbuf + got, fsz - got);
                                    if (r <= 0) break;
                                    got += (size_t)r;
                                }
                                (void)close(fd);
                                if (got != fsz)
                                {
                                    if (heap_buf != NULL) free(heap_buf);
                                }
                                else
                                {
                                    size_t off = 0u;
                                    while (off + sizeof(WfHdrDiskHdr) <= fsz && target->var_count < 32u)
                                    {
                                        WfHdrDiskHdr dh;
                                        memcpy(&dh, fbuf + off, sizeof(dh));
                                        if (dh.magic != BUSTER_WF_HR_DISK_MAGIC || dh.dev != dev || dh.ino != ino ||
                                            dh.file_count == 0u || dh.file_count > BUSTER_WF_HR_DISK_MAX_FILES ||
                                            dh.tok_count > BUSTER_WF_HR_REC_MAX_TOKS ||
                                            dh.dep_count > BUSTER_WF_HR_REC_MAX_DEPS ||
                                            dh.sym_count > BUSTER_WF_HR_REC_MAX_SYMS ||
                                            dh.mac_count > BUSTER_WF_HR_REC_MAX_MACS ||
                                            dh.i64_count > BUSTER_WF_HR_REC_MAX_LITS ||
                                            dh.f64_count > BUSTER_WF_HR_REC_MAX_LITS)
                                        {
                                            break;
                                        }
                                        const size_t files_off = off + sizeof(WfHdrDiskHdr);
                                        const size_t paths_off = files_off + (size_t)dh.file_count * sizeof(WfHdrDiskFile);
                                        const size_t tk_off = paths_off + (size_t)dh.path_bytes;
                                        const size_t td_off = tk_off + (size_t)dh.tok_count;
                                        const size_t dep_off = td_off + (size_t)dh.tok_count * sizeof(uint32_t);
                                        const size_t sym_off = dep_off + (size_t)dh.dep_count * sizeof(WfHdrDep);
                                        const size_t mac_off = sym_off + (size_t)dh.sym_count * sizeof(WfHdrSym);
                                        const size_t i64_off = mac_off + (size_t)dh.mac_count * sizeof(WfHdrMacEff);
                                        const size_t f64_off = i64_off + (size_t)dh.i64_count * sizeof(WfHdrI64Lit);
                                        const size_t str_off = f64_off + (size_t)dh.f64_count * sizeof(WfHdrF64Lit);
                                        const size_t pay_off = str_off + (size_t)dh.str_bytes;
                                        const size_t next_off = pay_off + (size_t)dh.payload_bytes;
                                        if (next_off > fsz) break;

                                        // Verify every transitive file's (dev, ino, size, mtime) via stat(), deduplicated per process!
                                        bool fresh = true;
                                        uint32_t n_po = 0u;
                                        for (uint32_t fi = 0u; fi < dh.file_count; fi += 1u)
                                        {
                                            WfHdrDiskFile df;
                                            memcpy(&df, fbuf + files_off + (size_t)fi * sizeof(WfHdrDiskFile), sizeof(df));
                                            if (df.path_off + df.path_len >= dh.path_bytes || fbuf[paths_off + df.path_off + df.path_len] != '\0')
                                            {
                                                fresh = false;
                                                break;
                                            }
                                            const uint32_t ss = wf_hdr_ino_hash(df.dev, df.ino) & (BUSTER_WF_HR_STAT_CACHE - 1u);
                                            WfHdrStatOk* const sc = &pool->stat_ok[ss];
                                            if (sc->dev == df.dev && sc->ino == df.ino && sc->size == df.size &&
                                                sc->mtime_sec == df.mtime_sec && sc->mtime_nsec == df.mtime_nsec)
                                            {
                                                if (df.pragma_once != 0u) n_po += 1u;
                                                continue;
                                            }
                                            struct stat fst;
                                            if (stat((const char*)(fbuf + paths_off + df.path_off), &fst) != 0 ||
                                                (uint64_t)fst.st_dev != df.dev || (uint64_t)fst.st_ino != df.ino ||
                                                (uint64_t)fst.st_size != df.size ||
                                                (uint64_t)fst.st_mtim.tv_sec != df.mtime_sec ||
                                                (uint64_t)fst.st_mtim.tv_nsec != df.mtime_nsec)
                                            {
                                                fresh = false;
                                                break;
                                            }
                                            *sc = (WfHdrStatOk){
                                                .dev = df.dev,
                                                .ino = df.ino,
                                                .size = df.size,
                                                .mtime_sec = df.mtime_sec,
                                                .mtime_nsec = df.mtime_nsec,
                                            };
                                            if (df.pragma_once != 0u) n_po += 1u;
                                        }
                                        if (!fresh)
                                        {
                                            off = next_off;
                                            continue;
                                        }

                                        if (pool->var_count >= BUSTER_WF_HR_MAX_VARS ||
                                            pool->tok_used + dh.tok_count > BUSTER_WF_HR_MAX_TOKS ||
                                            pool->dep_used + dh.dep_count > BUSTER_WF_HR_MAX_DEPS ||
                                            pool->sym_used + dh.sym_count > BUSTER_WF_HR_MAX_SYMS ||
                                            pool->mac_used + dh.mac_count > BUSTER_WF_HR_MAX_MAC_EFFS ||
                                            pool->hdr_used + n_po > BUSTER_WF_HR_MAX_HDR_EFFS ||
                                            pool->i64_used + dh.i64_count > BUSTER_WF_HR_MAX_I64 ||
                                            pool->f64_used + dh.f64_count > BUSTER_WF_HR_MAX_F64 ||
                                            pool->str_used + dh.str_bytes > BUSTER_WF_HR_STR_CAP)
                                        {
                                            break;
                                        }

                                        uint32_t vfs_base = 0u;
                                        if (dh.payload_bytes > 0u)
                                        {
                                            vfs_base = wf_vfs_arena_alloc_cold(eng, dh.payload_bytes + BUSTER_WF_SRC_PAD, 16u);
                                            if (vfs_base == 0u) break;
                                            memcpy(eng->src_arena + vfs_base, fbuf + pay_off, dh.payload_bytes);
                                            memset(eng->src_arena + vfs_base + dh.payload_bytes, 0, BUSTER_WF_SRC_PAD);
                                        }

                                        const uint32_t str_base = pool->str_used;
                                        if (dh.str_bytes > 0u)
                                        {
                                            memcpy(pool->strs + str_base, fbuf + str_off, dh.str_bytes);
                                            pool->str_used += dh.str_bytes;
                                        }

                                        const uint32_t vidx = pool->var_count++;
                                        WfHdrVariant* const v = &pool->vars[vidx];
                                        v->dev = dh.dev;
                                        v->ino = dh.ino;
                                        v->used_kw_mask[0] = dh.used_kw_mask[0];
                                        v->used_kw_mask[1] = dh.used_kw_mask[1];
                                        v->dir_idx = dh.dir_idx;

                                        v->tok_start = pool->tok_used;
                                        v->tok_count = dh.tok_count;
                                        if (dh.tok_count > 0u)
                                        {
                                            memcpy(pool->tok_kind + v->tok_start, fbuf + tk_off, dh.tok_count);
                                            memcpy(pool->tok_data + v->tok_start, fbuf + td_off, (size_t)dh.tok_count * sizeof(uint32_t));
                                            uint8_t* const dk = pool->tok_kind + v->tok_start;
                                            uint32_t* const dd = pool->tok_data + v->tok_start;
                                            for (uint32_t i = 0u; i < dh.tok_count; i += 1u)
                                            {
                                                if (dk[i] == WF_TOK_STR) dd[i] += vfs_base;
                                            }
                                            pool->tok_used += dh.tok_count;
                                        }

                                        v->dep_start = pool->dep_used;
                                        v->dep_count = dh.dep_count;
                                        if (dh.dep_count > 0u)
                                        {
                                            memcpy(pool->deps + v->dep_start, fbuf + dep_off, (size_t)dh.dep_count * sizeof(WfHdrDep));
                                            for (uint32_t i = 0u; i < dh.dep_count; i += 1u) pool->deps[v->dep_start + i].name_off += str_base;
                                            pool->dep_used += dh.dep_count;
                                        }

                                        v->sym_start = pool->sym_used;
                                        v->sym_count = dh.sym_count;
                                        if (dh.sym_count > 0u)
                                        {
                                            memcpy(pool->syms + v->sym_start, fbuf + sym_off, (size_t)dh.sym_count * sizeof(WfHdrSym));
                                            for (uint32_t i = 0u; i < dh.sym_count; i += 1u) pool->syms[v->sym_start + i].name_off += str_base;
                                            pool->sym_used += dh.sym_count;
                                        }

                                        v->mac_start = pool->mac_used;
                                        v->mac_count = dh.mac_count;
                                        if (dh.mac_count > 0u)
                                        {
                                            memcpy(pool->macs + v->mac_start, fbuf + mac_off, (size_t)dh.mac_count * sizeof(WfHdrMacEff));
                                            for (uint32_t i = 0u; i < dh.mac_count; i += 1u)
                                            {
                                                WfHdrMacEff* const m = &pool->macs[v->mac_start + i];
                                                m->name_off += str_base;
                                                if (m->eff_kind == 3u) m->val_a += vfs_base;
                                            }
                                            pool->mac_used += dh.mac_count;
                                        }

                                        v->hdr_start = pool->hdr_used;
                                        v->hdr_count = n_po;
                                        if (n_po > 0u)
                                        {
                                            for (uint32_t fi = 0u; fi < dh.file_count; fi += 1u)
                                            {
                                                WfHdrDiskFile df;
                                                memcpy(&df, fbuf + files_off + (size_t)fi * sizeof(WfHdrDiskFile), sizeof(df));
                                                if (df.pragma_once != 0u)
                                                {
                                                    pool->hdrs[pool->hdr_used++] = (WfHdrGuardEff){
                                                        .dev = df.dev,
                                                        .ino = df.ino,
                                                        .vfs_idx = UINT32_MAX,
                                                        .pragma_once = 1u,
                                                    };
                                                }
                                            }
                                        }

                                        v->i64_start = pool->i64_used;
                                        v->i64_count = dh.i64_count;
                                        if (dh.i64_count > 0u)
                                        {
                                            memcpy(pool->i64s + v->i64_start, fbuf + i64_off, (size_t)dh.i64_count * sizeof(WfHdrI64Lit));
                                            pool->i64_used += dh.i64_count;
                                        }

                                        v->f64_start = pool->f64_used;
                                        v->f64_count = dh.f64_count;
                                        if (dh.f64_count > 0u)
                                        {
                                            memcpy(pool->f64s + v->f64_start, fbuf + f64_off, (size_t)dh.f64_count * sizeof(WfHdrF64Lit));
                                            pool->f64_used += dh.f64_count;
                                        }

                                        v->batch_epoch = 0u;
                                        v->has_float = dh.has_float;
                                        v->used_inc_next = dh.used_inc_next;
                                        v->next_var = target->head_var;
                                        target->head_var = (uint16_t)(vidx + 1u);
                                        target->var_count += 1u;
                                        off = next_off;
                                    }
                                    if (heap_buf != NULL) free(heap_buf);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_hdr_rec_finish_cold(WfEngine* eng)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    if (pool == NULL || pool->rec_depth == 0u)
    {
        eng->hdr_rec_active = false;
        eng->hdr_rec = NULL;
    }
    else
    {
        WfHdrRecorder* const rec = &pool->rec_stack[pool->rec_depth - 1u];
        const WfHdrVariant* committed = NULL;
        const uint32_t hc_start_saved = rec->hdr_cache_base;
        const uint32_t hc_end_saved = eng->hdr_cache_count;
        const uint32_t rec_inc_depth = rec->inc_depth;

        const bool ok_commit = !rec->aborted && !eng->failed &&
                               eng->pp_if_depth == rec->if_depth_base &&
                               !eng->pp_deferred_macro && eng->pp_spill_head == eng->pp_spill_tail &&
                               pool->var_count < BUSTER_WF_HR_MAX_VARS &&
                               pool->tok_used + rec->tok_count <= BUSTER_WF_HR_MAX_TOKS &&
                               pool->dep_used + rec->dep_count <= BUSTER_WF_HR_MAX_DEPS &&
                               pool->sym_used + rec->sym_count <= BUSTER_WF_HR_MAX_SYMS &&
                               pool->mac_used + rec->mac_count <= BUSTER_WF_HR_MAX_MAC_EFFS &&
                               pool->i64_used + rec->i64_count <= BUSTER_WF_HR_MAX_I64 &&
                               pool->f64_used + rec->f64_count <= BUSTER_WF_HR_MAX_F64 &&
                               pool->ip_used + rec->ip_count <= BUSTER_WF_HR_MAX_IPS;

        if (ok_commit)
        {
            uint32_t slot = wf_hdr_ino_hash(rec->dev, rec->ino);
            WfHdrInoSlot* target = NULL;
            for (uint32_t pr = 0u; pr < 64u; pr += 1u)
            {
                WfHdrInoSlot* const s = &pool->ino_ht[slot];
                if ((s->dev == 0u && s->ino == 0u) || (s->dev == rec->dev && s->ino == rec->ino))
                {
                    target = s;
                    break;
                }
                slot = (slot + 1u) & (BUSTER_WF_HR_INO_HT - 1u);
            }
            if (target != NULL && target->var_count < 32u)
            {
                // Collect newly touched VFS-backed headers (for hdr_cache guard/pragma_once replay):
                const uint32_t hc_start = rec->hdr_cache_base;
                const uint32_t hc_end = eng->hdr_cache_count;
                uint32_t n_he = 0u;
                bool hdrs_ok = true;
                for (uint32_t hi = hc_start; hi < hc_end; hi += 1u)
                {
                    if (rec->compose && (eng->hdr_cache[hi].dev != rec->dev || eng->hdr_cache[hi].ino != rec->ino)) continue;
                    if (eng->hdr_cache[hi].vfs_idx >= 0) n_he += 1u;
                    else if (eng->hdr_cache[hi].pragma_once) { hdrs_ok = false; break; }
                }
                // A compositional variant with include points needs its header's own entry: its continuation frame takes the
                // header's path and source from it.
                if (rec->compose && rec->ip_count > 0u && n_he == 0u) hdrs_ok = false;
                if (hdrs_ok && pool->hdr_used + n_he <= BUSTER_WF_HR_MAX_HDR_EFFS)
                {
                    const uint32_t vidx = pool->var_count++;
                    WfHdrVariant* const v = &pool->vars[vidx];
                    v->dev = rec->dev;
                    v->ino = rec->ino;
                    v->used_kw_mask[0] = rec->used_kw_mask[0];
                    v->used_kw_mask[1] = rec->used_kw_mask[1];
                    v->dir_idx = rec->dir_idx;
                    v->batch_tok_epoch = 0u;
                    v->tok_start = pool->tok_used;
                    v->tok_count = rec->tok_count;
                    if (rec->tok_count > 0u)
                    {
                        memcpy(pool->tok_kind + v->tok_start, rec->tok_kind, rec->tok_count);
                        memcpy(pool->tok_data + v->tok_start, rec->tok_data, (size_t)rec->tok_count * sizeof(uint32_t));
                        pool->tok_used += rec->tok_count;
                    }
                    v->dep_start = pool->dep_used;
                    v->dep_count = rec->dep_count;
                    if (rec->dep_count > 0u)
                    {
                        memcpy(pool->deps + v->dep_start, rec->deps, (size_t)rec->dep_count * sizeof(WfHdrDep));
                        pool->dep_used += rec->dep_count;
                    }
                    v->sym_start = pool->sym_used;
                    v->sym_count = rec->sym_count;
                    if (rec->sym_count > 0u)
                    {
                        memcpy(pool->syms + v->sym_start, rec->syms, (size_t)rec->sym_count * sizeof(WfHdrSym));
                        pool->sym_used += rec->sym_count;
                    }
                    v->mac_start = pool->mac_used;
                    v->mac_count = rec->mac_count;
                    if (rec->mac_count > 0u)
                    {
                        memcpy(pool->macs + v->mac_start, rec->macs, (size_t)rec->mac_count * sizeof(WfHdrMacEff));
                        pool->mac_used += rec->mac_count;
                    }
                    v->hdr_start = pool->hdr_used;
                    v->hdr_count = n_he;
                    for (uint32_t hi = hc_start; hi < hc_end; hi += 1u)
                    {
                        const WfHdrCacheEntry* const ce = &eng->hdr_cache[hi];
                        if (rec->compose && (ce->dev != rec->dev || ce->ino != rec->ino)) continue;
                        if (ce->vfs_idx >= 0)
                        {
                            pool->hdrs[pool->hdr_used++] = (WfHdrGuardEff){
                                .dev = ce->dev,
                                .ino = ce->ino,
                                .vfs_idx = (uint32_t)ce->vfs_idx,
                                .pragma_once = ce->pragma_once ? 1u : 0u,
                            };
                        }
                    }
                    v->i64_start = pool->i64_used;
                    v->i64_count = rec->i64_count;
                    if (rec->i64_count > 0u)
                    {
                        memcpy(pool->i64s + v->i64_start, rec->i64s, (size_t)rec->i64_count * sizeof(WfHdrI64Lit));
                        pool->i64_used += rec->i64_count;
                    }
                    v->f64_start = pool->f64_used;
                    v->f64_count = rec->f64_count;
                    if (rec->f64_count > 0u)
                    {
                        memcpy(pool->f64s + v->f64_start, rec->f64s, (size_t)rec->f64_count * sizeof(WfHdrF64Lit));
                        pool->f64_used += rec->f64_count;
                    }
                    v->ip_start = pool->ip_used;
                    v->ip_count = rec->ip_count;
                    if (rec->ip_count > 0u)
                    {
                        memcpy(pool->ips + pool->ip_used, rec->ips, (size_t)rec->ip_count * sizeof(WfHdrIncPoint));
                        pool->ip_used += rec->ip_count;
                    }
                    v->batch_epoch = eng->batch_ident_persist ? eng->batch_ident_epoch : 0u;
                    v->has_float = rec->has_float ? 1u : 0u;
                    v->used_inc_next = rec->used_inc_next ? 1u : 0u;
                    v->next_var = target->head_var;
                    target->dev = rec->dev;
                    target->ino = rec->ino;
                    target->head_var = (uint16_t)(vidx + 1u);
                    target->var_count += 1u;
                    committed = v;
                }
            }
        }
        if (committed == NULL && pool->var_count == rec->var_count_start)
        {
            pool->str_used = rec->str_rec_start;
        }

        // Pop this recorder frame and restore/merge into parent frame (if any)!
        pool->rec_depth -= 1u;
        if (pool->rec_depth > 0u)
        {
            WfHdrRecorder* const parent = &pool->rec_stack[pool->rec_depth - 1u];
            eng->hdr_rec = parent;
            if (parent->compose)
            {
                // A compositional parent keeps an include point, not the child's content: it neither merges nor aborts. It
                // resumes when its own child's frame is done; a header recorded further down (under a replay's
                // continuation frame) leaves it suspended.
                if (parent->suspend_depth == rec_inc_depth) parent->suspend_depth = 0u;
                eng->hdr_rec_active = parent->suspend_depth == 0u && !parent->aborted;
            }
            else
            {
                eng->hdr_rec_active = !parent->aborted;
                if (eng->hdr_rec_active)
                {
                    if (committed != NULL)
                    {
                        wf_hdr_rec_merge_variant_cold(eng, committed, rec->sym_ident_ids, rec->ldef_kw_mask);
                    }
                    else
                    {
                        wf_hdr_rec_abort_cold(eng);
                    }
                }
            }
        }
        else
        {
            eng->hdr_rec = NULL;
            eng->hdr_rec_active = false;
        }
        wf_hdr_rec_clear_tables_cold(rec);

        // Opt-in cross-process header cache (--hdr-cache <dir>, default OFF): persist top-level recorded headers!
        if (committed != NULL && eng->hdr_cache_enabled && rec_inc_depth == 1u)
        {
            wf_hdr_disk_save_cold(eng, committed, hc_start_saved, hc_end_saved);
        }
    }
}

BUSTER_WF_WARM_FE
static const WfHdrVariant* wf_hdr_try_match_cold(WfEngine* eng, uint64_t dev, uint64_t ino, uint32_t dir_idx)
{
    const WfHdrVariant* result;
    bool done = false;
    if (__builtin_expect(eng->hdr_cache_enabled && eng->inc_depth == 0u, 0))
    {
        wf_hdr_disk_load_cold(eng, dev, ino);
    }
    const WfHdrReplayPool* const pool = eng->hdr_pool;
    if (pool == NULL || pool->var_count == 0u)
    {
        result = NULL;
    }
    else
    {
        uint32_t slot = wf_hdr_ino_hash(dev, ino);
        uint16_t cur = 0u;
        for (uint32_t pr = 0u; pr < 64u; pr += 1u)
        {
            const WfHdrInoSlot* const s = &pool->ino_ht[slot];
            if (s->dev == 0u && s->ino == 0u)
            {
                result = NULL;
                done = true;
                break;
            }
            if (s->dev == dev && s->ino == ino)
            {
                cur = s->head_var;
                break;
            }
            slot = (slot + 1u) & (BUSTER_WF_HR_INO_HT - 1u);
        }
        if (!done)
        {
            const uint32_t cur_epoch = eng->batch_ident_persist ? eng->batch_ident_epoch : 0u;
            while (cur != 0u)
            {
                const WfHdrVariant* const v = &pool->vars[cur - 1u];
                cur = v->next_var;
                if (v->used_inc_next != 0u && v->dir_idx != dir_idx) continue;
                if (((eng->is_macro_bits[0] & v->used_kw_mask[0]) | (eng->is_macro_bits[1] & v->used_kw_mask[1])) != 0u) continue;
                if (eng->i64_count + v->i64_count >= BUSTER_WF_MAX_I64_POOL ||
                    eng->f64_count + v->f64_count >= BUSTER_WF_MAX_F64_POOL)
                {
                    continue;
                }

                // Check pragma_once collision with already-included headers in this TU:
                bool match = true;
                const WfHdrGuardEff* const hes = pool->hdrs + v->hdr_start;
                for (uint32_t hi = 0u; hi < v->hdr_count; hi += 1u)
                {
                    if (hes[hi].pragma_once != 0u)
                    {
                        for (uint32_t ci = 0u; ci < eng->hdr_cache_count; ci += 1u)
                        {
                            if (eng->hdr_cache[ci].pragma_once &&
                                eng->hdr_cache[ci].dev == hes[hi].dev && eng->hdr_cache[ci].ino == hes[hi].ino)
                            {
                                match = false;
                                break;
                            }
                        }
                        if (!match) break;
                    }
                }
                if (!match) continue;

                const bool fast_id = (cur_epoch != 0u && v->batch_epoch == cur_epoch);
                const WfHdrDep* const deps = pool->deps + v->dep_start;
                // A compositional variant's first segment is checked here; each later one when its include point is done.
                const uint32_t dep_n = v->ip_count != 0u ? pool->ips[v->ip_start].dep_end : v->dep_count;
                const uint32_t sym_n = v->ip_count != 0u ? pool->ips[v->ip_start].sym_end : v->sym_count;
                if (__builtin_expect(fast_id, 1))
                {
                    // M2.6a: Direct O(1) bitset check over permanent batch_id (zero hash lookups or str compares!).
                    const uint64_t* const def_bits = eng->is_defined_bits;
                    const uint64_t* const mac_bits = eng->is_macro_bits;
                    for (uint32_t di = 0u; di < dep_n; di += 1u)
                    {
                        const WfHdrDep* const d = &deps[di];
                        const uint32_t id = d->batch_id;
                        const bool is_def = (id != 0u) && (((def_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
                        if (d->kind == 0u)
                        {
                            if (is_def) { match = false; break; }
                        }
                        else
                        {
                            if (!is_def) { match = false; break; }
                            if (d->kind == 1u)
                            {
                                const uint32_t mid = (((mac_bits[id >> 6] >> (id & 63u)) & 1u) != 0u) ? eng->macro_of_ident[id] : 0u;
                                if (mid == 0u || eng->macro_def_hash[mid] != d->def_hash) { match = false; break; }
                            }
                        }
                    }
                    if (!match) continue;
                    if (eng->has_macros)
                    {
                        const WfHdrSym* const restrict syms = pool->syms + v->sym_start;
                        uint64_t bad = 0u;
                        uint32_t si = 0u;
                        for (; si + 4u <= sym_n; si += 4u)
                        {
                            const uint32_t i0 = syms[si].must_not_be_macro ? syms[si].batch_id : 0u;
                            const uint32_t i1 = syms[si + 1u].must_not_be_macro ? syms[si + 1u].batch_id : 0u;
                            const uint32_t i2 = syms[si + 2u].must_not_be_macro ? syms[si + 2u].batch_id : 0u;
                            const uint32_t i3 = syms[si + 3u].must_not_be_macro ? syms[si + 3u].batch_id : 0u;
                            bad |= ((mac_bits[i0 >> 6] >> (i0 & 63u)) |
                                    (mac_bits[i1 >> 6] >> (i1 & 63u)) |
                                    (mac_bits[i2 >> 6] >> (i2 & 63u)) |
                                    (mac_bits[i3 >> 6] >> (i3 & 63u))) & 1u;
                        }
                        for (; si < sym_n; si += 1u)
                        {
                            const uint32_t id = syms[si].must_not_be_macro ? syms[si].batch_id : 0u;
                            bad |= (mac_bits[id >> 6] >> (id & 63u)) & 1u;
                        }
                        if (bad != 0u) match = false;
                    }
                    if (match)
                    {
                        result = v;
                        done = true;
                        break;
                    }
                    continue;
                }

                // Check all macro dependencies (1-instruction bloom reject for undef deps!):
                for (uint32_t di = 0u; di < dep_n; di += 1u)
                {
                    const WfHdrDep* const d = &deps[di];
                    const uint32_t h = d->hash;
                    const uint64_t bm = wf_bloom_mask(h);
                    const bool bloom_hit = eng->has_defines && ((eng->defined_bloom[wf_bloom_word(h)] & bm) == bm);
                    if (d->kind == 0u)
                    {
                        if (bloom_hit)
                        {
                            const uint32_t id = wf_lookup_ident_ro_len_hash(eng, pool->strs + d->name_off, d->name_len, h);
                            if (id != 0u && (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
                            {
                                match = false;
                                break;
                            }
                        }
                    }
                    else
                    {
                        if (!bloom_hit) { match = false; break; }
                        const uint32_t id = wf_lookup_ident_ro_len_hash(eng, pool->strs + d->name_off, d->name_len, h);
                        if (id == 0u || (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) == 0u))
                        {
                            match = false;
                            break;
                        }
                        if (d->kind == 1u)
                        {
                            const uint32_t mid = (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u) ? eng->macro_of_ident[id] : 0u;
                            if (mid == 0u || eng->macro_def_hash[mid] != d->def_hash)
                            {
                                match = false;
                                break;
                            }
                        }
                    }
                }
                if (!match) continue;

                // Read-only bloom verify that no plain identifier in this header is currently a macro in this TU!
                const WfHdrSym* const syms = pool->syms + v->sym_start;
                for (uint32_t si = 0u; si < sym_n; si += 1u)
                {
                    const WfHdrSym* const s = &syms[si];
                    if (s->must_not_be_macro != 0u && eng->has_macros)
                    {
                        const uint32_t h = s->hash;
                        const uint64_t bm = wf_bloom_mask(h);
                        if (__builtin_expect((eng->defined_bloom[wf_bloom_word(h)] & bm) == bm, 0))
                        {
                            const uint32_t id = wf_lookup_ident_ro_len_hash(eng, pool->strs + s->name_off, s->name_len, h);
                            if (id != 0u && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
                            {
                                match = false;
                                break;
                            }
                        }
                    }
                }
                if (match)
                {
                    result = v;
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                result = NULL;
            }
        }
    }
    return result;
}

// A variant's segment: everything for a flat variant; for a compositional one, the part before its first include
// point (seg 0) or between include points seg and seg + 1.
typedef struct WfHdrSeg WfHdrSeg;
struct WfHdrSeg
{
    uint32_t tok_a;
    uint32_t tok_b;
    uint32_t mac_a;
    uint32_t mac_b;
    uint32_t dep_a;
    uint32_t dep_b;
    uint32_t sym_a;
    uint32_t sym_b;
};

static inline WfHdrSeg wf_hdr_seg_bounds(const WfHdrReplayPool* pool, const WfHdrVariant* v, uint32_t seg)
{
    const WfHdrIncPoint* const ips = pool->ips + v->ip_start;
    const bool first = seg == 0u;
    const bool last = seg >= v->ip_count;
    return (WfHdrSeg){
        .tok_a = first ? 0u : ips[seg - 1u].tok_end,
        .tok_b = last ? v->tok_count : ips[seg].tok_end,
        .mac_a = first ? 0u : ips[seg - 1u].mac_end,
        .mac_b = last ? v->mac_count : ips[seg].mac_end,
        .dep_a = first ? 0u : ips[seg - 1u].dep_end,
        .dep_b = last ? v->dep_count : ips[seg].dep_end,
        .sym_a = first ? 0u : ips[seg - 1u].sym_end,
        .sym_b = last ? v->sym_count : ips[seg].sym_end,
    };
}

// Replays one segment of a variant into the tile at fill. Segment 0 also registers the header, merges into a flat
// parent recording and copies the variant's literals (their bases go out through io_i64_base and io_f64_base, and
// later segments read them back).
BUSTER_WF_WARM_FE
static uint32_t wf_hdr_replay_seg_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t fill, uint32_t seg,
                                       uint32_t* io_i64_base, uint32_t* io_f64_base)
{
    WfHdrReplayPool* const pool = eng->hdr_pool;
    WfTile* const tile = eng->tile;
    const bool parent_rec = eng->hdr_rec_active;
    eng->hdr_rec_active = false;
    const bool fast_id = eng->batch_ident_persist && v->batch_epoch != 0u && v->batch_epoch == eng->batch_ident_epoch;
    const WfHdrSeg sg = wf_hdr_seg_bounds(pool, v, seg);

    const WfHdrSym* const syms = pool->syms + v->sym_start;
    const uint32_t nsym = sg.sym_b;
    // Lazily bake permanent batch_id token data ONCE per variant epoch -> zero per-token remap scatter on all subsequent replays!
    if (__builtin_expect(fast_id && v->tok_count > 0u && v->batch_tok_epoch != eng->batch_ident_epoch, 0))
    {
        WfHdrVariant* const vm = &pool->vars[(uint32_t)(v - pool->vars)];
        const uint8_t* const vk_all = pool->tok_kind + v->tok_start;
        const uint32_t* const vd_all = pool->tok_data + v->tok_start;
        uint32_t* const vdb_all = pool->tok_data_batch + v->tok_start;
        const uint32_t vt_cnt = v->tok_count;
        memcpy(vdb_all, vd_all, (size_t)vt_cnt * sizeof(uint32_t));
        const __m512i v_id_bake = _mm512_set1_epi8((char)WF_TOK_IDENT);
        for (uint32_t bi = 0u; bi < vt_cnt; bi += 64u)
        {
            __m512i vk_b;
            if (bi + 64u <= vt_cnt)
            {
                vk_b = _mm512_loadu_si512((const void*)(vk_all + bi));
            }
            else
            {
                vk_b = _mm512_maskz_loadu_epi8((__mmask64)((UINT64_C(1) << (vt_cnt - bi)) - 1u), (const void*)(vk_all + bi));
            }
            uint64_t m_id = (uint64_t)_mm512_cmpeq_epi8_mask(vk_b, v_id_bake);
            while (m_id != 0u)
            {
                const uint32_t b = (uint32_t)__builtin_ctzll(m_id);
                m_id &= m_id - 1u;
                vdb_all[bi + b] = syms[vd_all[bi + b]].batch_id;
            }
        }
        vm->batch_tok_epoch = eng->batch_ident_epoch;
    }
    const bool tok_batch_ok = fast_id && (v->tok_count == 0u || v->batch_tok_epoch == eng->batch_ident_epoch);

    // 1. Intern unique symbols (skipped completely when tok_batch_ok && !parent_rec!).
    uint32_t remap[BUSTER_WF_HR_REC_MAX_SYMS];
    if (__builtin_expect(!tok_batch_ok || parent_rec, 0))
    {
        if (__builtin_expect(fast_id, 1))
        {
            for (uint32_t si = sg.sym_a; si < nsym; si += 1u) remap[si] = syms[si].batch_id;
        }
        else
        {
            for (uint32_t si = sg.sym_a; si < nsym; si += 1u)
            {
                if (si + 8u < nsym)
                {
                    const WfHdrSym* const ps = &syms[si + 8u];
                    if (ps->name_len <= 8u)
                    {
                        _mm_prefetch((const char*)(eng->t1s_sets + ((ps->hash >> (32u - eng->t1s_shift)) & eng->t1s_mask)), _MM_HINT_T0);
                    }
                    else if (ps->name_len <= 24u)
                    {
                        _mm_prefetch((const char*)(eng->t1_sets + (ps->hash & eng->t1_mask)), _MM_HINT_T0);
                    }
                    else
                    {
                        _mm_prefetch((const char*)(eng->l2_idents + (ps->hash & BUSTER_WF_L2_MASK)), _MM_HINT_T0);
                    }
                }
                const WfHdrSym* const s = &syms[si];
                remap[si] = wf_intern_len_hash(eng, pool->strs + s->name_off, s->name_len, s->hash);
            }
        }
    }

    // 2. Replay macro #define / #undef side effects in exact order (M2.6a fast_id: zero T1S/T1M writes!):
    static const uint64_t wf_always_plain_bits[4] = {
        UINT64_C(0xfffffffffffffffd),
        UINT64_C(0x0000000000000001),
        UINT64_C(0xfffffffffff38000),
        UINT64_C(0x7fffffffffffffff),
    };
    uint64_t child_ldef_kw[2] = { 0u, 0u };
    const WfHdrMacEff* const restrict macs = pool->macs + v->mac_start;
    WfMacro* const restrict mac_tbl = eng->macros;
    WfMacFast* const restrict mf_tbl = eng->mac_fast;
    uint16_t* const restrict mac_of_id = eng->macro_of_ident;
    uint32_t* const restrict mac_id_tbl = eng->macro_ident_id;
    uint64_t* const restrict def_hash_tbl = eng->macro_def_hash;
    uint32_t* const restrict pdep_tbl = eng->macro_pdep;
    uint32_t* const restrict mac_ver = eng->ident_mac_ver;
    uint64_t* const restrict imb = eng->is_macro_bits;
    uint64_t* const restrict idb = eng->is_defined_bits;
    uint64_t* const restrict bloom = eng->defined_bloom;
    const bool has_pdep = (eng->pp_plan_dep_used != 0u);
    bool has_def = eng->has_defines;
    bool any_def = false;
    uint32_t mac_cnt = eng->macro_count;
    const uint32_t nmac = sg.mac_b;
    uint32_t mi = sg.mac_a;
    // Dedicated zero-branch-bloat fast_id batch replay loop (~95% of header replays in musl/lua batches!).
    if (__builtin_expect(fast_id && !parent_rec && !eng->pp_has_line_macros && !has_pdep &&
                         (nmac > mi) && (mac_cnt + (nmac - mi) < BUSTER_WF_MAX_MACROS), 1))
    {
        for (; mi < nmac; mi += 1u)
        {
            if (mi + 8u < nmac)
            {
                const WfHdrMacEff* const pm = &macs[mi + 8u];
                const uint32_t pid = pm->batch_id;
                if (pid < BUSTER_WF_MAX_IDENTS)
                {
                    _mm_prefetch((const char*)(mac_of_id + pid), _MM_HINT_T0);
                    _mm_prefetch((const char*)(mac_ver + pid), _MM_HINT_T0);
                }
                _mm_prefetch((const char*)(bloom + (pm->hash & 511u)), _MM_HINT_T0);
            }
            const WfHdrMacEff* const me = &macs[mi];
            const uint8_t ek = me->eff_kind;
            const uint32_t id = me->batch_id;
            if (__builtin_expect(ek == 0u, 0))
            {
                if (has_def && id != 0u && (((idb[id >> 6] >> (id & 63u)) & 1u) != 0u))
                {
                    eng->macro_count = mac_cnt;
                    wf_pp_undef_id(eng, id);
                }
                continue;
            }
            if (__builtin_expect(id == 0u || id >= BUSTER_WF_MAX_IDENTS, 0)) break;
            uint32_t mid = mac_of_id[id];
            if (mid == 0u)
            {
                mid = ++mac_cnt;
                mac_of_id[id] = (uint16_t)mid;
                mac_id_tbl[mid] = id;
            }
            uint64_t mf64 = 0u;
            if (ek == 2u)
            {
                const uint8_t vk = (uint8_t)me->val_a;
                const uint32_t vd = me->val_b;
                const uint32_t ap = (uint32_t)((wf_always_plain_bits[vk >> 6] >> (vk & 63u)) & 1u);
                const uint8_t fl = (uint8_t)((vk == WF_TOK_INT ? BUSTER_WF_MAC_HAS_INT : 0u) | (ap ? BUSTER_WF_MAC_ALWAYS_PLAIN : 0u));
                mac_tbl[mid] = (WfMacro){
                    .ident_id = id,
                    .mac_kind = WF_MAC_SINGLE,
                    .single_kind = vk,
                    .flags = fl,
                    .single_data = vd,
                    .single_len = 4u,
                    .const_int_val = vk == WF_TOK_INT ? (int64_t)(int32_t)vd : 0,
                };
                mf64 = (uint64_t)(3u - ap) | ((uint64_t)vk << 8) | (UINT64_C(4) << 16) | ((uint64_t)vd << 32);
            }
            else if (ek == 1u)
            {
                mac_tbl[mid] = (WfMacro){
                    .ident_id = id,
                    .mac_kind = WF_MAC_EMPTY,
                    .flags = BUSTER_WF_MAC_ALWAYS_PLAIN,
                };
                mf64 = 1u;
            }
            else
            {
                mac_tbl[mid] = (WfMacro){
                    .ident_id = id,
                    .mac_kind = WF_MAC_LAZY,
                    .tok_start = me->val_a,
                    .tok_count = me->val_b,
                };
                if (__builtin_expect(me->val_b > 2048u, 0))
                {
                    eng->macro_count = mac_cnt;
                    wf_pp_parse_macro_body_cold(eng, mid, true);
                    wf_pp_sync_mac_fast(eng, mid, &mac_tbl[mid]);
                    goto wf_hdr_fast_mf_done;
                }
            }
            memcpy(&mf_tbl[mid], &mf64, sizeof(mf64));
        wf_hdr_fast_mf_done:;
            const uint32_t h = me->hash;
            def_hash_tbl[mid] = me->def_hash;
            pdep_tbl[mid] = 0u;
            const uint64_t id_bit = UINT64_C(1) << (id & 63u);
            imb[id >> 6] |= id_bit;
            idb[id >> 6] |= id_bit;
            bloom[wf_bloom_word(h)] |= wf_bloom_mask(h);
            mac_ver[id] += 1u;
            has_def = true;
            any_def = true;
        }
    }
    for (; mi < nmac; mi += 1u)
    {
        if (mi + 4u < nmac)
        {
            const WfHdrMacEff* const pm = &macs[mi + 4u];
            if (__builtin_expect(fast_id, 1))
            {
                const uint32_t pid = pm->batch_id;
                if (pid < BUSTER_WF_MAX_IDENTS)
                {
                    _mm_prefetch((const char*)(mac_of_id + pid), _MM_HINT_T0);
                    _mm_prefetch((const char*)(mac_ver + pid), _MM_HINT_T0);
                }
            }
            else if (mi + 8u < nmac)
            {
                const WfHdrMacEff* const pm8 = &macs[mi + 8u];
                if (pm8->name_len <= 8u)
                {
                    _mm_prefetch((const char*)(eng->t1s_sets + ((pm8->hash >> (32u - eng->t1s_shift)) & eng->t1s_mask)), _MM_HINT_T0);
                }
                else if (pm8->name_len <= 24u)
                {
                    _mm_prefetch((const char*)(eng->t1_sets + (pm8->hash & eng->t1_mask)), _MM_HINT_T0);
                }
                else
                {
                    _mm_prefetch((const char*)(eng->l2_idents + (pm8->hash & BUSTER_WF_L2_MASK)), _MM_HINT_T0);
                }
            }
        }
        const WfHdrMacEff* const me = &macs[mi];
        const uint8_t ek = me->eff_kind;
        const uint32_t h = me->hash;
        if (__builtin_expect(ek == 0u, 0))
        {
            if (has_def)
            {
                if (__builtin_expect(fast_id, 1))
                {
                    const uint32_t id = me->batch_id;
                    if (id >= 1u && id < 128u) child_ldef_kw[id >> 6] |= UINT64_C(1) << (id & 63u);
                    if (id != 0u && (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
                    {
                        eng->macro_count = mac_cnt;
                        wf_pp_undef_id(eng, id);
                    }
                }
                else
                {
                    const uint64_t bm = wf_bloom_mask(h);
                    if ((eng->defined_bloom[wf_bloom_word(h)] & bm) == bm)
                    {
                        const uint32_t id = wf_lookup_ident_ro_len_hash(eng, pool->strs + me->name_off, me->name_len, h);
                        if (id >= 1u && id < 128u) child_ldef_kw[id >> 6] |= UINT64_C(1) << (id & 63u);
                        if (id != 0u && (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
                        {
                            eng->macro_count = mac_cnt;
                            wf_pp_undef_id(eng, id);
                        }
                    }
                }
            }
            continue;
        }
        uint32_t prev_id_cnt = 0u;
        WfT1Entry* t1e = NULL;
        uint64_t k8 = 0u;
        uint32_t id = 0u;
        if (__builtin_expect(fast_id && me->batch_id != 0u, 1))
        {
            id = me->batch_id;
        }
        else
        {
            prev_id_cnt = eng->ident_count;
            const uint8_t* const nm = pool->strs + me->name_off;
            const uint32_t nl = me->name_len;
            if (nl >= 1u && nl <= 8u)
            {
                k8 = wf_load_key8_safe(nm, nl);
                id = (uint32_t)wf_t1s_intern_8_cold(eng, nl, k8, h);
            }
            else if (nl <= 24u)
            {
                const __m256i vk = wf_load_key24_safe(nm, nl);
                t1e = wf_t1_intern_24_entry_cold(eng, nl, vk, (uint64_t)h);
                id = t1e != NULL ? t1e->data : 0u;
            }
            else
            {
                id = (uint32_t)wf_intern_l2(eng, nm, nl, h, 0u);
            }
        }
        if (__builtin_expect(id == 0u || id >= BUSTER_WF_MAX_IDENTS, 0)) continue;
        if (__builtin_expect(id < 128u, 0)) child_ldef_kw[id >> 6] |= UINT64_C(1) << (id & 63u);
        uint32_t mid = mac_of_id[id];
        if (mid == 0u)
        {
            if (__builtin_expect(mac_cnt + 1u >= BUSTER_WF_MAX_MACROS, 0))
            {
                wf_fail_cold(eng, "macro table capacity exceeded");
                continue;
            }
            mid = ++mac_cnt;
            mac_of_id[id] = (uint16_t)mid;
            mac_id_tbl[mid] = id;
        }
        uint64_t mf64 = 0u;
        if (ek == 2u)
        {
            const uint8_t vk = (uint8_t)me->val_a;
            const uint32_t vd = me->val_b;
            const uint32_t ap = (uint32_t)((wf_always_plain_bits[vk >> 6] >> (vk & 63u)) & 1u);
            const uint8_t fl = (uint8_t)((vk == WF_TOK_INT ? BUSTER_WF_MAC_HAS_INT : 0u) | (ap ? BUSTER_WF_MAC_ALWAYS_PLAIN : 0u));
            mac_tbl[mid] = (WfMacro){
                .ident_id = id,
                .mac_kind = WF_MAC_SINGLE,
                .single_kind = vk,
                .flags = fl,
                .single_data = vd,
                .single_len = 4u,
                .const_int_val = vk == WF_TOK_INT ? (int64_t)(int32_t)vd : 0,
            };
            mf64 = (uint64_t)(3u - ap) | ((uint64_t)vk << 8) | (UINT64_C(4) << 16) | ((uint64_t)vd << 32);
        }
        else if (ek == 1u)
        {
            mac_tbl[mid] = (WfMacro){
                .ident_id = id,
                .mac_kind = WF_MAC_EMPTY,
                .flags = BUSTER_WF_MAC_ALWAYS_PLAIN,
            };
            mf64 = 1u;
        }
        else
        {
            mac_tbl[mid] = (WfMacro){
                .ident_id = id,
                .mac_kind = WF_MAC_LAZY,
                .tok_start = me->val_a,
                .tok_count = me->val_b,
            };
            if (__builtin_expect(me->val_b > 2048u, 0))
            {
                eng->macro_count = mac_cnt;
                wf_pp_parse_macro_body_cold(eng, mid, true);
                wf_pp_sync_mac_fast(eng, mid, &mac_tbl[mid]);
                goto wf_hdr_mac_fast_done;
            }
        }
        memcpy(&mf_tbl[mid], &mf64, sizeof(mf64));
    wf_hdr_mac_fast_done:;
        def_hash_tbl[mid] = me->def_hash;
        pdep_tbl[mid] = 0u;
        const uint64_t id_bit = UINT64_C(1) << (id & 63u);
        eng->is_macro_bits[id >> 6] |= id_bit;
        eng->is_defined_bits[id >> 6] |= id_bit;
        eng->defined_bloom[wf_bloom_word(h)] |= wf_bloom_mask(h);
        has_def = true;
        any_def = true;
        if (__builtin_expect(!fast_id || me->batch_id == 0u, 0))
        {
            const uint8_t* const nm = pool->strs + me->name_off;
            const uint32_t nl = me->name_len;
            const bool dyn = wf_id_needs_dyn_line(eng, id, WF_TOK_MACRO_IDENT);
            if (nl >= 1u && nl <= 8u)
            {
                wf_t1s_update_kind(eng, k8, h, nl, id, WF_TOK_MACRO_IDENT, dyn);
            }
            else if (t1e != NULL)
            {
                t1e->kind = WF_TOK_MACRO_IDENT;
                t1e->gen = (uint16_t)(eng->t1_gen | (dyn ? 0x8000u : 0u));
            }
            else if (id <= prev_id_cnt)
            {
                wf_caches_install_baked(eng, nm, nl, id, WF_TOK_MACRO_IDENT);
            }
        }
        else if (__builtin_expect(eng->pp_has_line_macros && wf_id_needs_dyn_line(eng, id, WF_TOK_MACRO_IDENT), 0))
        {
            eng->batch_has_dyn_line_override = true;
            const uint8_t rk = id <= BUSTER_WF_KW_COUNT ? wf_kw_tok_kind[id] : WF_TOK_IDENT;
            wf_caches_install_baked(eng, pool->strs + me->name_off, me->name_len, id, rk);
        }
        mac_ver[id] += 1u;
        if (__builtin_expect(has_pdep && (((eng->pp_plan_dep_bits[id >> 6] >> (id & 63u)) & 1u) != 0u), 0))
        {
            eng->pp_macro_gen += 1u;
        }
    }
    eng->macro_count = mac_cnt;
    if (any_def)
    {
        eng->has_macros = true;
        eng->has_defines = true;
    }

    // 3. Replay nested hdr_cache guard/pragma_once registrations:
    const WfHdrGuardEff* const hes = pool->hdrs + v->hdr_start;
    const uint32_t nhe = seg == 0u ? v->hdr_count : 0u;
    for (uint32_t hi = 0u; hi < nhe; hi += 1u)
    {
        const WfHdrGuardEff* const he = &hes[hi];
        bool found = false;
        for (uint32_t ci = 0u; ci < eng->hdr_cache_count; ci += 1u)
        {
            if (eng->hdr_cache[ci].dev == he->dev && eng->hdr_cache[ci].ino == he->ino)
            {
                if (he->pragma_once != 0u) eng->hdr_cache[ci].pragma_once = true;
                found = true;
                break;
            }
        }
        if (!found && he->vfs_idx < eng->vfs_count)
        {
            if (__builtin_expect(eng->hdr_cache_count >= BUSTER_WF_MAX_HDR_CACHE, 0))
            {
                wf_fail_cold(eng, "header cache capacity exceeded");
                break;
            }
            const WfVfsEntry* const ve = &eng->vfs_entries[he->vfs_idx];
            eng->hdr_cache[eng->hdr_cache_count++] = (WfHdrCacheEntry){
                .dev = ve->dev,
                .ino = ve->ino,
                .src_start = ve->src_start,
                .src_end = ve->src_end,
                .path_off = ve->path_off,
                .path_len = ve->path_len,
                .req_off = ve->req_angled ? ve->req_off : 0u,
                .req_hash = ve->req_angled ? ve->req_hash : 0u,
                .req_len = ve->req_angled ? ve->req_len : 0u,
                .req_angled = ve->req_angled,
                .pragma_once = he->pragma_once != 0u,
                .guard_checked = false,
                .vfs_idx = (int16_t)he->vfs_idx,
                .dir_idx = ve->dir_idx,
                .guard_id = 0u,
            };
        }
        else if (!found && he->pragma_once != 0u)
        {
            if (__builtin_expect(eng->hdr_cache_count >= BUSTER_WF_MAX_HDR_CACHE, 0))
            {
                wf_fail_cold(eng, "header cache capacity exceeded");
                break;
            }
            eng->hdr_cache[eng->hdr_cache_count++] = (WfHdrCacheEntry){
                .dev = he->dev,
                .ino = he->ino,
                .pragma_once = true,
                .vfs_idx = -1,
            };
        }
    }

    // 3b. If replayed inside a parent header recording, merge this child's effects into the parent recorder!
    eng->hdr_rec_active = parent_rec;
    if (parent_rec && seg == 0u)
    {
        wf_hdr_rec_merge_variant_cold(eng, v, remap, child_ldef_kw);
    }

    // 4. Copy i64 & f64 literals (once, with segment 0):
    const uint32_t i64_base = seg == 0u ? eng->i64_count : *io_i64_base;
    const uint32_t f64_base = seg == 0u ? eng->f64_count : *io_f64_base;
    *io_i64_base = i64_base;
    *io_f64_base = f64_base;
    const uint32_t ni64 = seg == 0u ? v->i64_count : 0u;
    const uint32_t nf64 = seg == 0u ? v->f64_count : 0u;
    for (uint32_t i = 0u; i < ni64; i += 1u)
    {
        const WfHdrI64Lit lit = pool->i64s[v->i64_start + i];
        const uint32_t dst = eng->i64_count++;
        eng->i64_pool[dst] = lit.val;
        eng->i64_type[dst] = lit.ty;
        eng->i64_is_ll[dst] = lit.is_ll;
    }
    for (uint32_t i = 0u; i < nf64; i += 1u)
    {
        const WfHdrF64Lit flt = pool->f64s[v->f64_start + i];
        const uint32_t dst = eng->f64_count++;
        eng->f64_pool[dst] = flt.bits;
        eng->f64_is_f32[dst] = flt.is_f32;
    }
    if (v->has_float != 0u) tile->saw_float = true;

    // 5. Blast post-PP tokens directly into WfTile (pure 2x memcpy when tok_batch_ok && !has_i64 && !has_f64!).
    const uint32_t nt = sg.tok_b - sg.tok_a;
    const uint32_t max_tile = BUSTER_WF_TILE_MAX - 64u;
    const uint32_t avail = max_tile > fill ? (max_tile - fill) : 0u;
    const uint32_t fit = nt < avail ? nt : avail;
    if (nt > 0u)
    {
        const uint8_t* const rk = pool->tok_kind + v->tok_start + sg.tok_a;
        const uint32_t* const rd = (tok_batch_ok ? pool->tok_data_batch : pool->tok_data) + v->tok_start + sg.tok_a;
        if (fit > 0u)
        {
            uint32_t* const td = tile->data + fill;
            if (fit <= 64u)
            {
                const __mmask64 km = fit == 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << fit) - 1u));
                _mm512_storeu_si512((void*)(tile->kind + fill), _mm512_maskz_loadu_epi8(km, rk));
                for (uint32_t ci = 0u; ci < fit; ci += 16u)
                {
                    const uint32_t cr = fit - ci;
                    const __mmask16 dm = cr >= 16u ? ~(__mmask16)0 : (__mmask16)((1u << cr) - 1u);
                    _mm512_storeu_si512((void*)(td + ci), _mm512_maskz_loadu_epi32(dm, rd + ci));
                }
            }
            else
            {
                memcpy(tile->kind + fill, rk, fit);
                memcpy(td, rd, (size_t)fit * sizeof(uint32_t));
            }
            const bool has_i64 = v->i64_count != 0u;
            const bool has_f64 = v->has_float != 0u;
            if (__builtin_expect(!tok_batch_ok || has_i64 || has_f64, 0))
            {
                const __m512i v_ident = _mm512_set1_epi8((char)WF_TOK_IDENT);
                const __m512i v_i64 = _mm512_set1_epi8((char)WF_TOK_INT64);
                const __m512i v_f64 = _mm512_set1_epi8((char)WF_TOK_FLOAT);
                uint32_t i = 0u;
                while (i < fit)
                {
                    __m512i vk;
                    if (i + 64u <= fit)
                    {
                        vk = _mm512_loadu_si512((const void*)(rk + i));
                    }
                    else
                    {
                        const __mmask64 tail_m = (UINT64_C(1) << (fit - i)) - 1u;
                        vk = _mm512_maskz_loadu_epi8(tail_m, (const void*)(rk + i));
                    }
                    if (!tok_batch_ok)
                    {
                        uint64_t m_id = (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_ident);
                        while (m_id != 0u)
                        {
                            const uint32_t b = (uint32_t)__builtin_ctzll(m_id);
                            m_id &= m_id - 1u;
                            td[i + b] = remap[rd[i + b]];
                        }
                    }
                    if (__builtin_expect(has_i64, 0))
                    {
                        uint64_t m_i64 = (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_i64);
                        while (m_i64 != 0u)
                        {
                            const uint32_t b = (uint32_t)__builtin_ctzll(m_i64);
                            m_i64 &= m_i64 - 1u;
                            td[i + b] = i64_base + rd[i + b];
                        }
                    }
                    if (__builtin_expect(has_f64, 0))
                    {
                        uint64_t m_f64 = (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_f64);
                        while (m_f64 != 0u)
                        {
                            const uint32_t b = (uint32_t)__builtin_ctzll(m_f64);
                            m_f64 &= m_f64 - 1u;
                            td[i + b] = f64_base + rd[i + b];
                        }
                    }
                    i += 64u;
                }
            }
        }
        if (__builtin_expect(nt > fit, 0))
        {
            for (uint32_t i = fit; i < nt; i += 1u)
            {
                const uint8_t k = rk[i];
                uint32_t d = rd[i];
                if (!tok_batch_ok && k == WF_TOK_IDENT) d = remap[d];
                else if (__builtin_expect(k == WF_TOK_INT64, 0)) d = i64_base + d;
                else if (__builtin_expect(k == WF_TOK_FLOAT, 0)) d = f64_base + d;
                if (eng->pp_spill_tail < eng->pp_spill_cap)
                {
                    eng->pp_spill[eng->pp_spill_tail++] = (WfPpTok){
                        .kind = k,
                        .len = 0u,
                        .flags = 0u,
                        .hs_len = 0u,
                        .data = d,
                        .src_off = 0u,
                        .hs_off = 0u,
                    };
                }
                else
                {
                    eng->failed = true;
                    eng->fail_reason = "hdr replay spill exhausted";
                    break;
                }
            }
        }
        eng->stats.total_tokens += nt;
    }
    const uint32_t nfill = fill + fit;
    tile->count = nfill;
    return nfill;
}

static uint32_t wf_hdr_cont_start_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t fill, uint32_t i64_base, uint32_t f64_base);

// Replays a matched variant: all of a flat one, or a compositional one's first segment, after which a continuation
// frame performs its include points and replays the segments between them.
BUSTER_WF_WARM_FE
static uint32_t wf_hdr_apply_replay_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t fill)
{
    uint32_t i64_base = 0u;
    uint32_t f64_base = 0u;
    uint32_t nfill = wf_hdr_replay_seg_cold(eng, v, fill, 0u, &i64_base, &f64_base);
    if (v->ip_count != 0u && !eng->failed)
    {
        nfill = wf_hdr_cont_start_cold(eng, v, nfill, i64_base, f64_base);
    }
    return nfill;
}

// Whether segment seg (after include point seg) of a compositional variant holds in the macro state its child left:
// the segment's dependencies, its plain identifiers that must not be macros, and the keywords the variant uses.
BUSTER_WF_WARM_FE
static bool wf_hdr_seg_ok_cold(const WfEngine* eng, const WfHdrVariant* v, uint32_t seg)
{
    const WfHdrReplayPool* const pool = eng->hdr_pool;
    const WfHdrSeg sg = wf_hdr_seg_bounds(pool, v, seg);
    const bool fast_id = eng->batch_ident_persist && v->batch_epoch != 0u && v->batch_epoch == eng->batch_ident_epoch;
    bool ok = ((eng->is_macro_bits[0] & v->used_kw_mask[0]) | (eng->is_macro_bits[1] & v->used_kw_mask[1])) == 0u;
    for (uint32_t di = sg.dep_a; ok && di < sg.dep_b; di += 1u)
    {
        const WfHdrDep* const d = &pool->deps[v->dep_start + di];
        const uint32_t id = fast_id ? d->batch_id : wf_lookup_ident_ro_len_hash(eng, pool->strs + d->name_off, d->name_len, d->hash);
        const bool is_def = id != 0u && (((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
        if (d->kind == 0u)
        {
            ok = !is_def;
        }
        else
        {
            ok = is_def;
            if (ok && d->kind == 1u)
            {
                const uint32_t mid = (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u) ? eng->macro_of_ident[id] : 0u;
                ok = mid != 0u && eng->macro_def_hash[mid] == d->def_hash;
            }
        }
    }
    if (ok && eng->has_macros)
    {
        if (__builtin_expect(fast_id, 1))
        {
            const WfHdrSym* const restrict syms = pool->syms + v->sym_start;
            const uint64_t* const restrict mac_bits = eng->is_macro_bits;
            uint64_t bad = 0u;
            uint32_t si = sg.sym_a;
            for (; si + 4u <= sg.sym_b; si += 4u)
            {
                const uint32_t i0 = syms[si].must_not_be_macro ? syms[si].batch_id : 0u;
                const uint32_t i1 = syms[si + 1u].must_not_be_macro ? syms[si + 1u].batch_id : 0u;
                const uint32_t i2 = syms[si + 2u].must_not_be_macro ? syms[si + 2u].batch_id : 0u;
                const uint32_t i3 = syms[si + 3u].must_not_be_macro ? syms[si + 3u].batch_id : 0u;
                bad |= ((mac_bits[i0 >> 6] >> (i0 & 63u)) |
                        (mac_bits[i1 >> 6] >> (i1 & 63u)) |
                        (mac_bits[i2 >> 6] >> (i2 & 63u)) |
                        (mac_bits[i3 >> 6] >> (i3 & 63u))) & 1u;
            }
            for (; si < sg.sym_b; si += 1u)
            {
                const uint32_t id = syms[si].must_not_be_macro ? syms[si].batch_id : 0u;
                bad |= (mac_bits[id >> 6] >> (id & 63u)) & 1u;
            }
            if (bad != 0u) ok = false;
        }
        else
        {
            for (uint32_t si = sg.sym_a; ok && si < sg.sym_b; si += 1u)
            {
                const WfHdrSym* const sy = &pool->syms[v->sym_start + si];
                if (sy->must_not_be_macro != 0u)
                {
                    const uint32_t id = wf_lookup_ident_ro_len_hash(eng, pool->strs + sy->name_off, sy->name_len, sy->hash);
                    ok = id == 0u || (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) == 0u);
                }
            }
        }
    }
    return ok;
}

// A segment does not hold: the continuation frame becomes the header's own frame again, at the line after include
// point seg, with the #if levels the header had open there, and the lexer goes on with the header's text.
BUSTER_WF_WARM_FE
static void wf_hdr_cont_fallback_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t seg)
{
    const uint32_t d = eng->inc_depth;
    WfHdrCont* const c = &eng->inc_cont[d];
    const WfHdrIncPoint* const ip = &eng->hdr_pool->ips[v->ip_start + seg - 1u];
    const WfHdrCacheEntry* const ce = &eng->hdr_cache[c->hdr_idx];
    const uint32_t depth = c->if_base + ip->rel_if_depth;
    if (depth > 64u || eng->pp_if_depth != c->if_base)
    {
        wf_fail_cold(eng, "header replay could not resume its header's text");
    }
    else
    {
        WfIncFrame* const fr = &eng->inc_stack[d];
        fr->src_start = ce->src_start;
        fr->src_end = ce->src_end;
        fr->saved_pos = ip->next;
        fr->line_off = ip->line_off;
        fr->line_num = ip->line_num;
        fr->hdr_idx = c->hdr_idx;
        fr->if_depth_base = c->if_base;
        if (ip->rel_if_depth > 0u) memcpy(eng->pp_if_stack + c->if_base, ip->if_snap, ip->rel_if_depth);
        eng->pp_if_depth = depth;
        eng->cur_src_start = fr->src_start;
        eng->cur_src_end = fr->src_end;
        eng->lex_pos = ip->next;
    }
    c->var_plus1 = 0u;
}

// The continuation frame on top of the include stack goes on: it replays the segment after the include point it last
// performed, then performs the next include point by running its #include directive again. It returns when a child
// frame needs the lexer (and resumes when that frame pops), when the header's text takes over, or when the variant is
// done and its frame is popped.
BUSTER_WF_WARM_FE
static uint32_t wf_hdr_cont_advance_cold(WfEngine* eng, uint32_t fill)
{
    bool more = true;
    while (more && !eng->failed)
    {
        const uint32_t d = eng->inc_depth;
        WfHdrCont* const c = &eng->inc_cont[d];
        const WfHdrVariant* const v = &eng->hdr_pool->vars[c->var_plus1 - 1u];
        bool seg_ok = true;
        if (c->next_ip > 0u)
        {
            seg_ok = wf_hdr_seg_ok_cold(eng, v, c->next_ip);
            if (seg_ok)
            {
                uint32_t i64_base = c->i64_base;
                uint32_t f64_base = c->f64_base;
                fill = wf_hdr_replay_seg_cold(eng, v, fill, c->next_ip, &i64_base, &f64_base);
            }
            else
            {
                wf_hdr_cont_fallback_cold(eng, v, c->next_ip);
                more = false;
            }
        }
        if (seg_ok && c->next_ip >= v->ip_count)
        {
            c->var_plus1 = 0u;
            (void)wf_pp_pop_include_cold(eng);
            more = false;
        }
        else if (seg_ok)
        {
            const WfHdrIncPoint* const ip = &eng->hdr_pool->ips[v->ip_start + c->next_ip];
            c->next_ip += 1u;
            const uint64_t np = wf_pp_handle_include_cold(eng, ip->q, ip->next, ip->is_next != 0u);
            if (eng->inc_depth > d)
            {
                eng->lex_pos = np;
                more = false;
            }
            else if (eng->hdr_replay_var != NULL)
            {
                const WfHdrVariant* const rv = eng->hdr_replay_var;
                eng->hdr_replay_var = NULL;
                fill = wf_hdr_apply_replay_cold(eng, rv, fill);
                more = eng->inc_depth == d;
            }
        }
    }
    return fill;
}

// Pushes a compositional variant's continuation frame: an empty range with its header's path and directory, so its
// directives resolve as in the header's own frame.
BUSTER_WF_WARM_FE
static uint32_t wf_hdr_cont_start_cold(WfEngine* eng, const WfHdrVariant* v, uint32_t fill, uint32_t i64_base, uint32_t f64_base)
{
    int32_t hidx = -1;
    for (uint32_t ci = 0u; ci < eng->hdr_cache_count && hidx < 0; ci += 1u)
    {
        if (eng->hdr_cache[ci].dev == v->dev && eng->hdr_cache[ci].ino == v->ino) hidx = (int32_t)ci;
    }
    uint32_t nfill = fill;
    if (hidx < 0 || eng->inc_depth + 1u >= BUSTER_WF_MAX_INC_DEPTH)
    {
        wf_fail_cold(eng, "header replay continuation has no header entry");
    }
    else
    {
        const WfHdrCacheEntry* const ce = &eng->hdr_cache[hidx];
        eng->inc_stack[eng->inc_depth].saved_pos = (uint32_t)eng->lex_pos;
        eng->inc_depth += 1u;
        const uint32_t d = eng->inc_depth;
        WfIncFrame* const nf = &eng->inc_stack[d];
        memset(nf, 0, sizeof(*nf));
        nf->line_off = ce->src_start;
        nf->line_num = 1;
        nf->dir_idx = ce->dir_idx;
        nf->file_path_off = ce->path_off;
        nf->file_path_len = ce->path_len;
        nf->virt_file_off = ce->path_off;
        nf->virt_file_len = ce->path_len;
        nf->if_depth_base = eng->pp_if_depth;
        nf->hdr_idx = -1;
        eng->cur_src_start = 0u;
        eng->cur_src_end = 0u;
        eng->lex_pos = 0u;
        eng->inc_cont[d] = (WfHdrCont){
            .var_plus1 = (uint32_t)(v - eng->hdr_pool->vars) + 1u,
            .next_ip = 0u,
            .hdr_idx = hidx,
            .if_base = eng->pp_if_depth,
            .i64_base = i64_base,
            .f64_base = f64_base,
        };
        nfill = wf_hdr_cont_advance_cold(eng, fill);
    }
    return nfill;
}

// ---------------------------------------------------------------------------
// 3. Raw Line-Splicing PP Tokenizer (for #define, #if, #line, ## paste)
// ---------------------------------------------------------------------------

static inline bool wf_pp_is_ident_start(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static inline bool wf_pp_is_ident_cont(uint8_t c)
{
    return wf_pp_is_ident_start(c) || (c >= '0' && c <= '9');
}

static inline bool wf_pp_has_backslash_avx512(const uint8_t* p, uint32_t len)
{
    bool result;
    bool done = false;
    const __m512i vbs = _mm512_set1_epi8('\\');
    uint32_t i = 0u;
    while (i + 64u <= len)
    {
        if (_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + i)), vbs) != 0u)
        {
            result = true;
            done = true;
            break;
        }
        i += 64u;
    }
    if (!done)
    {
        if (i < len)
        {
            // Both callers pass eng->src + offset (256B padded); avoid slow masked ZMM load.
            const uint64_t tail = (UINT64_C(1) << (len - i)) - 1u;
            if (((uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + i)), vbs) & tail) != 0u)
            {
                result = true;
                done = true;
            }
        }
        if (!done)
        {
            result = false;
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint32_t wf_pp_copy_spliced_cold(const uint8_t* src, uint64_t p, uint64_t end, uint8_t* dst, uint32_t cap)
{
    const __m512i vbs = _mm512_set1_epi8('\\');
    uint32_t w = 0u;
    while (p + 64u <= end && w + 66u < cap)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + p));
        const uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(v, vbs);
        if (__builtin_expect(m == 0u, 1))
        {
            _mm512_storeu_si512((void*)(dst + w), v);
            p += 64u;
            w += 64u;
            continue;
        }
        const uint32_t pre = (uint32_t)__builtin_ctzll(m);
        if (pre > 0u)
        {
            memcpy(dst + w, src + p, pre);
            p += pre;
            w += pre;
        }
        if (p + 1u < end && src[p + 1u] == '\n') { p += 2u; }
        else if (p + 2u < end && src[p + 1u] == '\r' && src[p + 2u] == '\n') { p += 3u; }
        else { dst[w++] = src[p++]; }
    }
    while (p < end && w + 2u < cap)
    {
        if (src[p] == '\\' && p + 1u < end && src[p + 1u] == '\n')
        {
            p += 2u;
            continue;
        }
        if (src[p] == '\\' && p + 2u < end && src[p + 1u] == '\r' && src[p + 2u] == '\n')
        {
            p += 3u;
            continue;
        }
        dst[w++] = src[p++];
    }
    dst[w] = '\0';
    return w;
}

BUSTER_WF_WARM_FE
static WfPpTok wf_pp_parse_num_tok_cold(WfEngine* eng, const uint8_t* buf, uint32_t nlen, uint32_t src_off, uint8_t flags)
{
    WfPpTok result;
    bool done = false;
    WfPpTok t;
    memset(&t, 0, sizeof(t));
    t.flags = flags;
    t.src_off = src_off;
    t.len = (uint8_t)(nlen < 255u ? nlen : 255u);

    bool is_hex = (nlen >= 2u && buf[0] == '0' && (buf[1] == 'x' || buf[1] == 'X'));
    bool is_float = false;
    for (uint32_t i = 0u; i < nlen; i += 1u)
    {
        const uint8_t c = buf[i];
        if (c == '.') { is_float = true; break; }
        if (!is_hex && (c == 'e' || c == 'E'))
        {
            if (i + 1u < nlen && ((buf[i + 1u] >= '0' && buf[i + 1u] <= '9') ||
                                  ((buf[i + 1u] == '+' || buf[i + 1u] == '-') && i + 2u < nlen && buf[i + 2u] >= '0' && buf[i + 2u] <= '9')))
            {
                is_float = true;
            }
            break;
        }
        if (is_hex && (c == 'p' || c == 'P'))
        {
            if (i + 1u < nlen && ((buf[i + 1u] >= '0' && buf[i + 1u] <= '9') ||
                                  ((buf[i + 1u] == '+' || buf[i + 1u] == '-') && i + 2u < nlen && buf[i + 2u] >= '0' && buf[i + 2u] <= '9')))
            {
                is_float = true;
            }
            break;
        }
    }
    if (is_float)
    {
        char tmp[96];
        const uint32_t cl = nlen < 90u ? nlen : 90u;
        memcpy(tmp, buf, cl);
        tmp[cl] = '\0';
        char* endp = NULL;
        const double dv = strtod(tmp, &endp);
        const uint32_t consumed = endp != NULL ? (uint32_t)(endp - tmp) : 0u;
        const bool valid_flt_suffix = (consumed == cl) ||
                                      (consumed + 1u == cl && (tmp[consumed] == 'f' || tmp[consumed] == 'F' || tmp[consumed] == 'l' || tmp[consumed] == 'L'));
        if (valid_flt_suffix)
        {
            if (__builtin_expect(eng->f64_count >= BUSTER_WF_MAX_F64_POOL, 0))
            {
                wf_fail_cold(eng, "floating-point literal pool exhausted");
                result = t;
                done = true;
            }
            else
            {
                const bool is_f32 = (consumed + 1u == cl && (tmp[consumed] == 'f' || tmp[consumed] == 'F'));
                uint64_t bits = 0u;
                if (is_f32)
                {
                    const float fv = (float)dv;
                    uint32_t fb = 0u;
                    memcpy(&fb, &fv, 4u);
                    bits = (uint64_t)fb;
                }
                else
                {
                    memcpy(&bits, &dv, 8u);
                }
                const uint32_t fid = eng->f64_count++;
                eng->f64_pool[fid] = bits;
                eng->f64_is_f32[fid] = is_f32 ? 1u : 0u;
                t.kind = WF_TOK_FLOAT;
                t.data = fid;
                result = t;
                done = true;
            }
        }
        else
        {
            if (!valid_flt_suffix)
            {
                t.kind = WF_TOK_PP_NUMBER;
                t.data = wf_pp_intern_raw(eng, buf, nlen);
                result = t;
                done = true;
            }
        }
    }
    if (!done)
    {
        uint64_t val = 0u;
        uint32_t i = 0u;
        if (is_hex)
        {
            i = 2u;
            while (i < nlen)
            {
                const uint8_t c = buf[i];
                if (c >= '0' && c <= '9') val = (val << 4) | (uint64_t)(c - '0');
                else if (c >= 'a' && c <= 'f') val = (val << 4) | (uint64_t)(c - 'a' + 10u);
                else if (c >= 'A' && c <= 'F') val = (val << 4) | (uint64_t)(c - 'A' + 10u);
                else break;
                i += 1u;
            }
        }
        else if (nlen >= 2u && buf[0] == '0' && (buf[1] == 'b' || buf[1] == 'B'))
        {
            i = 2u;
            while (i < nlen && (buf[i] == '0' || buf[i] == '1'))
            {
                val = (val << 1) | (uint64_t)(buf[i++] - '0');
            }
        }
        else if (nlen >= 2u && buf[0] == '0' && buf[1] >= '0' && buf[1] <= '7')
        {
            i = 1u;
            while (i < nlen && buf[i] >= '0' && buf[i] <= '7')
            {
                val = (val << 3) | (uint64_t)(buf[i++] - '0');
            }
        }
        else
        {
            while (i < nlen && buf[i] >= '0' && buf[i] <= '9')
            {
                val = val * 10u + (uint64_t)(buf[i++] - '0');
            }
        }
        bool is_u = false;
        uint32_t l_cnt = 0u;
        bool has_non_suffix = false;
        while (i < nlen)
        {
            const uint8_t c = buf[i++];
            if (c == 'u' || c == 'U') is_u = true;
            else if (c == 'l' || c == 'L') l_cnt += 1u;
            else has_non_suffix = true;
        }
        if (has_non_suffix)
        {
            t.kind = WF_TOK_PP_NUMBER;
            t.data = wf_pp_intern_raw(eng, buf, nlen);
            result = t;
        }
        else
        {
            const bool is_l = (l_cnt != 0u);

            const bool fits_s32 = !is_u && !is_l && val <= (uint64_t)INT32_MAX;
            if (fits_s32)
            {
                t.kind = WF_TOK_INT;
                t.data = (uint32_t)val;
                result = t;
            }
            else
            {
                uint32_t ty;
                if (is_l || val > UINT32_MAX) ty = wf_ty_scalar(3u, is_u || (!is_l && val > (uint64_t)INT64_MAX));
                else if (is_u || (val > (uint64_t)INT32_MAX && (is_hex || buf[0] == '0'))) ty = wf_ty_scalar(2u, true);
                else ty = wf_ty_scalar(3u, false);

                if (__builtin_expect(eng->i64_count < BUSTER_WF_MAX_I64_POOL, 1))
                {
                    const uint32_t idx = eng->i64_count++;
                    eng->i64_pool[idx] = val;
                    eng->i64_type[idx] = ty;
                    eng->i64_is_ll[idx] = (l_cnt >= 2u) ? 1u : 0u;
                    t.kind = WF_TOK_INT64;
                    t.data = idx;
                    result = t;
                }
                else
                {
                    wf_fail_cold(eng, "64-bit integer literal pool exhausted");
                    t.kind = WF_TOK_INT;
                    t.data = (uint32_t)val;
                    result = t;
                }
            }
        }
    }
    return result;
}

static const uint8_t wf_pp_single_tok[256] __attribute__((aligned(64))) = {
    ['('] = WF_TOK_LPAREN,
    [')'] = WF_TOK_RPAREN,
    ['['] = WF_TOK_LBRACKET,
    [']'] = WF_TOK_RBRACKET,
    ['{'] = WF_TOK_LBRACE,
    ['}'] = WF_TOK_RBRACE,
    [';'] = WF_TOK_SEMI,
    [','] = WF_TOK_COMMA,
    ['.'] = WF_TOK_DOT,
    [':'] = WF_TOK_COLON,
    ['?'] = WF_TOK_QUESTION,
    ['~'] = WF_TOK_BITNOT,
    ['!'] = WF_TOK_LNOT,
    ['+'] = WF_TOK_PLUS,
    ['-'] = WF_TOK_MINUS,
    ['*'] = WF_TOK_STAR,
    ['/'] = WF_TOK_SLASH,
    ['%'] = WF_TOK_PERCENT,
    ['&'] = WF_TOK_AMP,
    ['|'] = WF_TOK_BITOR,
    ['^'] = WF_TOK_BITXOR,
    ['<'] = WF_TOK_LT,
    ['>'] = WF_TOK_GT,
    ['='] = WF_TOK_ASSIGN,
    ['#'] = WF_TOK_PP_STR,
};

BUSTER_WF_WARM_FE
static uint32_t wf_pp_lex_buffer_cold(WfEngine* eng, const uint8_t* buf, uint32_t len, uint32_t base_src_off,
                                      bool in_src_arena, WfPpTok* out, uint32_t out_cap)
{
    uint32_t n = 0u;
    uint32_t p = 0u;
    bool had_space = false;

    while (p < len && n < out_cap)
    {
        const uint8_t c = buf[p];
        if (c <= ' ')
        {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v')
            {
                had_space = true;
                p += 1u;
                while (p < len && (buf[p] == ' ' || buf[p] == '\t')) p += 1u;
                continue;
            }
        }
        if (c == '/' && p + 1u < len)
        {
            const uint8_t c_next = buf[p + 1u];
            if (c_next == '/')
            {
                had_space = true;
                p += 2u;
                const uint8_t* const nl = (const uint8_t*)memchr(buf + p, '\n', len - p);
                p = nl != NULL ? (uint32_t)(nl - buf) : len;
                continue;
            }
            if (c_next == '*')
            {
                had_space = true;
                p += 2u;
                const __m512i vstar = _mm512_set1_epi8('*');
                const __m512i vslash = _mm512_set1_epi8('/');
                uint64_t prev_star = 0u;
                bool closed = false;
                while (p < len)
                {
                    const uint32_t rem = len - p;
                    const uint64_t lim = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                    const __m512i v = _mm512_loadu_si512((const void*)(buf + p));
                    const uint64_t st = (uint64_t)_mm512_cmpeq_epi8_mask(v, vstar) & lim;
                    const uint64_t sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, vslash) & lim;
                    const uint64_t cm = ((st << 1) | prev_star) & sl;
                    if (cm != 0u)
                    {
                        p += (uint32_t)__builtin_ctzll(cm) + 1u;
                        closed = true;
                        break;
                    }
                    prev_star = st >> 63;
                    p += rem >= 64u ? 64u : rem;
                }
                if (!closed) p = len;
                continue;
            }
        }

        const uint8_t fl = had_space ? BUSTER_WF_PP_SPACE : 0u;
        const uint32_t cur_off = base_src_off + p;
        had_space = false;

        if (__builtin_expect(wf_pp_is_ident_start(c), 1))
        {
            // Check C11/C17 prefixed string/char literal (`L"`, `u"`, `U"`, `u8"`, `L'`, ...) only for L/u/U!
            if (__builtin_expect((c == 'L' || c == 'u' || c == 'U') && p + 1u < len, 0))
            {
                uint32_t lit_pref = 0u;
                if (buf[p + 1u] == '"' || buf[p + 1u] == '\'') lit_pref = 1u;
                else if (c == 'u' && p + 2u < len && buf[p + 1u] == '8' && (buf[p + 2u] == '"' || buf[p + 2u] == '\'')) lit_pref = 2u;
                if (lit_pref != 0u)
                {
                    const uint32_t qpos = p + lit_pref;
                    if (buf[qpos] == '"')
                    {
                        const uint32_t q = (uint32_t)wf_scan_string(buf, (uint64_t)qpos, (uint64_t)len);
                        const uint32_t slen = q - qpos;
                        uint32_t soff = in_src_arena ? (base_src_off + qpos) : wf_src_arena_copy_literal_cold(eng, buf + qpos, slen, lit_pref == 1u ? c : 0u);
                        out[n++] = (WfPpTok){ .kind = WF_TOK_STR, .len = (uint8_t)(slen < 255u ? slen : 255u), .flags = fl, .hs_len = 0u, .data = soff, .src_off = cur_off, .hs_off = 0u };
                        p = q;
                        continue;
                    }
                    uint32_t cval = 0u;
                    const uint64_t endq = wf_scan_char(buf, qpos, len, &cval);
                    out[n++] = (WfPpTok){ .kind = WF_TOK_INT, .len = (uint8_t)(endq - qpos), .flags = fl, .hs_len = 0u, .data = cval, .src_off = cur_off, .hs_off = 0u };
                    p = (uint32_t)endq;
                    continue;
                }
            }
            const uint32_t s = p;
            p += 1u;
            while (p < len)
            {
                // All callers guarantee >= 64B readable padding past buf + len (unmasked ZMM load).
                const __m512i v = _mm512_loadu_si512((const void*)(buf + p));
                const __mmask64 is_a = _mm512_cmplt_epu8_mask(
                    _mm512_sub_epi8(_mm512_or_si512(v, _mm512_set1_epi8(0x20)), _mm512_set1_epi8('a')),
                    _mm512_set1_epi8(26));
                const __mmask64 is_d = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8('0')), _mm512_set1_epi8(10));
                const __mmask64 is_u = _kor_mask64(
                    _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('_')),
                    _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('$')));
                const uint64_t stop = ~(uint64_t)(is_a | is_d | is_u);
                const uint32_t rem = len - p;
                if (__builtin_expect(stop != 0u || rem <= 64u, 1))
                {
                    const uint32_t adv = (uint32_t)_tzcnt_u64(stop);
                    p += adv < rem ? adv : rem;
                    break;
                }
                p += 64u;
            }
            const uint32_t ilen = p - s;
            const uint64_t baked = wf_pp_intern_baked(eng, buf + s, ilen);
            const uint32_t id = (uint32_t)baked;
            const uint8_t k = (uint8_t)(baked >> 32);
            out[n++] = (WfPpTok){ .kind = k, .len = (uint8_t)(ilen < 255u ? ilen : 255u), .flags = fl, .hs_len = 0u, .data = id, .src_off = cur_off, .hs_off = 0u };
            continue;
        }

        if ((uint8_t)(c - '0') <= 9u)
        {
            const uint32_t s = p;
            p += 1u;
            if (__builtin_expect(p >= len || (wf_ident_char_lut[buf[p]] == 0u && buf[p] != '.' && buf[p] != '$'), 1))
            {
                out[n++] = (WfPpTok){ .kind = WF_TOK_INT, .len = 1u, .flags = fl, .hs_len = 0u, .data = (uint32_t)(c - '0'), .src_off = cur_off, .hs_off = 0u };
                continue;
            }
            if (c != '0' && (uint8_t)(buf[p] - '0') <= 9u &&
                (p + 1u >= len || (wf_ident_char_lut[buf[p + 1u]] == 0u && buf[p + 1u] != '.' && buf[p + 1u] != '$')))
            {
                const uint32_t val2 = (uint32_t)(c - '0') * 10u + (uint32_t)(buf[p] - '0');
                p += 1u;
                out[n++] = (WfPpTok){ .kind = WF_TOK_INT, .len = 2u, .flags = fl, .hs_len = 0u, .data = val2, .src_off = cur_off, .hs_off = 0u };
                continue;
            }
            while (p < len)
            {
                const uint8_t ch = buf[p];
                if (wf_ident_char_lut[ch] != 0u || ch == '.' || ch == '$')
                {
                    p += 1u;
                }
                else if ((ch == '+' || ch == '-') && p > s &&
                         (buf[p - 1u] == 'e' || buf[p - 1u] == 'E' || buf[p - 1u] == 'p' || buf[p - 1u] == 'P'))
                {
                    p += 1u;
                }
                else break;
            }
            out[n++] = wf_pp_parse_num_tok_cold(eng, buf + s, p - s, cur_off, fl);
            continue;
        }

        if (c == '.' && p + 1u < len && (uint8_t)(buf[p + 1u] - '0') <= 9u)
        {
            const uint32_t s = p;
            p += 1u;
            while (p < len)
            {
                const uint8_t ch = buf[p];
                if (wf_ident_char_lut[ch] != 0u || ch == '.' || ch == '$') p += 1u;
                else if ((ch == '+' || ch == '-') && p > s &&
                         (buf[p - 1u] == 'e' || buf[p - 1u] == 'E' || buf[p - 1u] == 'p' || buf[p - 1u] == 'P')) p += 1u;
                else break;
            }
            out[n++] = wf_pp_parse_num_tok_cold(eng, buf + s, p - s, cur_off, fl);
            continue;
        }

        if (__builtin_expect(c == '"' || c == '\'', 0))
        {
            if (c == '"')
            {
                const uint32_t q = (uint32_t)wf_scan_string(buf, (uint64_t)p, (uint64_t)len);
                const uint32_t slen = q - p;
                uint32_t soff = in_src_arena ? (base_src_off + p) : wf_src_arena_copy_literal_cold(eng, buf + p, slen, 0u);
                out[n++] = (WfPpTok){ .kind = WF_TOK_STR, .len = (uint8_t)(slen < 255u ? slen : 255u), .flags = fl, .hs_len = 0u, .data = soff, .src_off = cur_off, .hs_off = 0u };
                p = q;
                continue;
            }
            uint32_t cval = 0u;
            const uint64_t endq = wf_scan_char(buf, p, len, &cval);
            out[n++] = (WfPpTok){ .kind = WF_TOK_INT, .len = (uint8_t)(endq - p), .flags = fl, .hs_len = 0u, .data = cval, .src_off = cur_off, .hs_off = 0u };
            p = (uint32_t)endq;
            continue;
        }

        // Punctuators: O(1) LUT fast path (~85% of punctuators) + multi-char fallback:
        const uint8_t c1 = (p + 1u < len) ? buf[p + 1u] : 0u;
        if (__builtin_expect(c1 != '=' && c1 != c && !(c == '-' && c1 == '>') && !(c == '.' && c1 == '.'), 1))
        {
            const uint8_t k = wf_pp_single_tok[c];
            if (k != 0u)
            {
                out[n++] = (WfPpTok){ .kind = k, .len = 1u, .flags = fl, .hs_len = 0u, .data = cur_off, .src_off = cur_off, .hs_off = 0u };
            }
            p += 1u;
            continue;
        }

        const uint8_t c2 = (p + 2u < len) ? buf[p + 2u] : 0u;
        uint8_t k = wf_pp_single_tok[c];
        uint32_t step = 1u;
        if (c == '.' && c1 == '.' && c2 == '.')
        {
            for (uint32_t di = 0u; di < 3u && n < out_cap; di += 1u)
            {
                out[n++] = (WfPpTok){ .kind = WF_TOK_DOT, .len = 1u, .flags = di == 0u ? fl : 0u, .hs_len = 0u, .data = cur_off + di, .src_off = cur_off + di, .hs_off = 0u };
            }
            p += 3u;
            continue;
        }
        static const uint8_t wf_pp_eq_tok[128] = {
            ['='] = WF_TOK_EQ, ['!'] = WF_TOK_NE, ['<'] = WF_TOK_LE, ['>'] = WF_TOK_GE,
            ['+'] = WF_TOK_ADD_ASSIGN, ['-'] = WF_TOK_SUB_ASSIGN, ['*'] = WF_TOK_MUL_ASSIGN,
            ['/'] = WF_TOK_DIV_ASSIGN, ['%'] = WF_TOK_MOD_ASSIGN, ['&'] = WF_TOK_AND_ASSIGN,
            ['|'] = WF_TOK_OR_ASSIGN, ['^'] = WF_TOK_XOR_ASSIGN,
        };
        static const uint8_t wf_pp_dup_tok[128] = {
            ['#'] = WF_TOK_PP_PASTE, ['+'] = WF_TOK_INC, ['-'] = WF_TOK_DEC,
            ['<'] = WF_TOK_SHL, ['>'] = WF_TOK_SHR, ['&'] = WF_TOK_LAND, ['|'] = WF_TOK_LOR,
        };
        if (c < 128u)
        {
            if (c1 == '=')
            {
                const uint8_t ek = wf_pp_eq_tok[c];
                if (ek != 0u) { k = ek; step = 2u; }
            }
            else if (c1 == c)
            {
                const uint8_t dk = wf_pp_dup_tok[c];
                if (dk != 0u)
                {
                    if ((c == '<' || c == '>') && c2 == '=')
                    {
                        k = (c == '<') ? WF_TOK_SHL_ASSIGN : WF_TOK_SHR_ASSIGN;
                        step = 3u;
                    }
                    else
                    {
                        k = dk;
                        step = 2u;
                    }
                }
            }
            else if (c == '-' && c1 == '>')
            {
                k = WF_TOK_ARROW;
                step = 2u;
            }
        }
        if (k != 0u)
        {
            out[n++] = (WfPpTok){ .kind = k, .len = (uint8_t)step, .flags = fl, .hs_len = 0u, .data = cur_off, .src_off = cur_off, .hs_off = 0u };
        }
        p += step;
    }
    return n;
}

// ---------------------------------------------------------------------------
// 4. Token Spelling, # Stringification, and ## Token Pasting
// ---------------------------------------------------------------------------

BUSTER_WF_WARM_FE
static uint32_t wf_pp_spell_tok_cold(const WfEngine* eng, const WfPpTok* t, uint8_t* dst, uint32_t cap)
{
    uint32_t result;
    if (cap == 0u)
    {
        result = 0u;
    }
    else
    {
        const uint8_t k = t->kind;
        if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || k == WF_TOK_PP_NUMBER || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST))
        {
            const uint32_t id = t->data;
            if (id != 0u && id < BUSTER_WF_MAX_IDENTS)
            {
                const uint32_t sl = (uint32_t)eng->ident_str_len[id];
                const uint32_t cp = sl < cap ? sl : cap;
                memcpy(dst, eng->str_pool + eng->ident_str_off[id], cp);
                result = cp;
            }
            else
            {
                result = 0u;
            }
        }
        else
        {
            if (k == WF_TOK_INT)
            {
                uint32_t v = t->data;
                uint8_t rev[12];
                uint32_t rn = 0u;
                do
                {
                    rev[rn++] = (uint8_t)('0' + (v % 10u));
                    v /= 10u;
                }
                while (v != 0u);
                const uint32_t cp = rn < cap ? rn : cap;
                for (uint32_t i = 0u; i < cp; i += 1u) dst[i] = rev[rn - 1u - i];
                result = cp;
            }
            else
            {
                if (k == WF_TOK_INT64 && t->data < eng->i64_count)
                {
                    const uint64_t v = eng->i64_pool[t->data];
                    const uint32_t ty = eng->i64_type[t->data];
                    const bool uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
                    const bool is64 = (ty & 3u) == 3u;
                    int w = snprintf((char*)dst, cap, is64 ? (uns ? "%lluUL" : "%lldL") : (uns ? "%lluU" : "%lld"),
                                     (unsigned long long)v);
                    result = w > 0 ? ((uint32_t)w < cap ? (uint32_t)w : cap - 1u) : 0u;
                }
                else
                {
                    if (k == WF_TOK_FLOAT && t->data < eng->f64_count)
                    {
                        double dv = 0.0;
                        if (eng->f64_is_f32[t->data])
                        {
                            float fv = 0.0f;
                            uint32_t fb = (uint32_t)eng->f64_pool[t->data];
                            memcpy(&fv, &fb, 4u);
                            dv = (double)fv;
                        }
                        else
                        {
                            memcpy(&dv, &eng->f64_pool[t->data], 8u);
                        }
                        int w = snprintf((char*)dst, cap, "%.17g", dv);
                        result = w > 0 ? ((uint32_t)w < cap ? (uint32_t)w : cap - 1u) : 0u;
                    }
                    else
                    {
                        if (k == WF_TOK_STR)
                        {
                            const uint32_t soff = t->data;
                            const uint64_t end = wf_scan_string(eng->src, soff, eng->src_arena_cap);
                            const uint32_t sl = (uint32_t)(end - soff);
                            const uint32_t cp = sl < cap ? sl : cap;
                            memcpy(dst, eng->src + soff, cp);
                            result = cp;
                        }
                        else
                        {
                            const char* s = "";
                            switch (k)
                            {
                                case WF_TOK_LPAREN: s = "("; break;
                                case WF_TOK_RPAREN: s = ")"; break;
                                case WF_TOK_LBRACKET: s = "["; break;
                                case WF_TOK_RBRACKET: s = "]"; break;
                                case WF_TOK_LBRACE: s = "{"; break;
                                case WF_TOK_RBRACE: s = "}"; break;
                                case WF_TOK_SEMI: s = ";"; break;
                                case WF_TOK_COMMA: s = ","; break;
                                case WF_TOK_DOT: s = "."; break;
                                case WF_TOK_COLON: s = ":"; break;
                                case WF_TOK_QUESTION: s = "?"; break;
                                case WF_TOK_BITNOT: s = "~"; break;
                                case WF_TOK_LNOT: s = "!"; break;
                                case WF_TOK_PLUS: s = "+"; break;
                                case WF_TOK_MINUS: s = "-"; break;
                                case WF_TOK_STAR: s = "*"; break;
                                case WF_TOK_SLASH: s = "/"; break;
                                case WF_TOK_PERCENT: s = "%"; break;
                                case WF_TOK_AMP: s = "&"; break;
                                case WF_TOK_BITOR: s = "|"; break;
                                case WF_TOK_BITXOR: s = "^"; break;
                                case WF_TOK_LT: s = "<"; break;
                                case WF_TOK_GT: s = ">"; break;
                                case WF_TOK_ASSIGN: s = "="; break;
                                case WF_TOK_ARROW: s = "->"; break;
                                case WF_TOK_INC: s = "++"; break;
                                case WF_TOK_DEC: s = "--"; break;
                                case WF_TOK_SHL: s = "<<"; break;
                                case WF_TOK_SHR: s = ">>"; break;
                                case WF_TOK_LE: s = "<="; break;
                                case WF_TOK_GE: s = ">="; break;
                                case WF_TOK_EQ: s = "=="; break;
                                case WF_TOK_NE: s = "!="; break;
                                case WF_TOK_LAND: s = "&&"; break;
                                case WF_TOK_LOR: s = "||"; break;
                                case WF_TOK_ADD_ASSIGN: s = "+="; break;
                                case WF_TOK_SUB_ASSIGN: s = "-="; break;
                                case WF_TOK_MUL_ASSIGN: s = "*="; break;
                                case WF_TOK_DIV_ASSIGN: s = "/="; break;
                                case WF_TOK_MOD_ASSIGN: s = "%="; break;
                                case WF_TOK_AND_ASSIGN: s = "&="; break;
                                case WF_TOK_OR_ASSIGN: s = "|="; break;
                                case WF_TOK_XOR_ASSIGN: s = "^="; break;
                                case WF_TOK_SHL_ASSIGN: s = "<<="; break;
                                case WF_TOK_SHR_ASSIGN: s = ">>="; break;
                                case WF_TOK_PP_PASTE: s = "##"; break;
                                case WF_TOK_PP_STR: s = "#"; break;
                                default: s = ""; break;
                            }
                            const uint32_t sl = (uint32_t)strlen(s);
                            const uint32_t cp = sl < cap ? sl : cap;
                            if (cp > 0u) memcpy(dst, s, cp);
                            result = cp;
                        }
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static WfPpTok wf_pp_stringify_cold(WfEngine* eng, const WfPpTok* toks, uint32_t count, uint32_t src_off, uint8_t flags)
{
    uint8_t buf[4096];
    uint32_t w = 0u;
    buf[w++] = '"';
    for (uint32_t i = 0u; i < count && w + 8u < sizeof(buf); i += 1u)
    {
        if (toks[i].kind == WF_TOK_PP_PLACEMARKER) continue;
        if (i > 0u && (toks[i].flags & BUSTER_WF_PP_SPACE) != 0u && w > 1u && buf[w - 1u] != ' ')
        {
            buf[w++] = ' ';
        }
        uint8_t sp[1024];
        const uint32_t sl = wf_pp_spell_tok_cold(eng, &toks[i], sp, (uint32_t)sizeof(sp) - 1u);
        if (toks[i].kind == WF_TOK_STR)
        {
            for (uint32_t j = 0u; j < sl && w + 4u < sizeof(buf); j += 1u)
            {
                if (sp[j] == '\\' || sp[j] == '"') buf[w++] = '\\';
                buf[w++] = sp[j];
            }
        }
        else
        {
            for (uint32_t j = 0u; j < sl && w + 4u < sizeof(buf); j += 1u)
            {
                buf[w++] = sp[j];
            }
        }
    }
    buf[w++] = '"';
    const uint32_t soff = wf_src_arena_copy_literal_cold(eng, buf, w, 0u);
    WfPpTok out = { .kind = WF_TOK_STR, .len = (uint8_t)(w < 255u ? w : 255u), .flags = flags, .hs_len = 0u, .data = soff, .src_off = src_off, .hs_off = 0u };
    return out;
}

BUSTER_WF_WARM_FE
static WfPpTok wf_pp_paste_pair_cold(WfEngine* eng, const WfPpTok* lhs, const WfPpTok* rhs)
{
    WfPpTok result;
    bool done = false;
    if (lhs->kind == WF_TOK_PP_PLACEMARKER)
    {
        WfPpTok r = *rhs;
        r.flags = (uint8_t)((r.flags & ~BUSTER_WF_PP_SPACE) | (lhs->flags & BUSTER_WF_PP_SPACE));
        result = r;
    }
    else
    {
        if (rhs->kind == WF_TOK_PP_PLACEMARKER)
        {
            result = *lhs;
        }
        else
        {
            const uint8_t lk = lhs->kind;
            const uint8_t rk = rhs->kind;
            const bool lhs_id = (lk == WF_TOK_IDENT || lk == WF_TOK_MACRO_IDENT || (lk >= WF_TOK_KW_FIRST && lk <= WF_TOK_KW_LAST));
            const bool rhs_id = (rk == WF_TOK_IDENT || rk == WF_TOK_MACRO_IDENT || rk == WF_TOK_PP_NUMBER || (rk >= WF_TOK_KW_FIRST && rk <= WF_TOK_KW_LAST));
            if (__builtin_expect(lhs_id && (rhs_id || rk == WF_TOK_INT) && lhs->data < BUSTER_WF_MAX_IDENTS, 1))
            {
                uint8_t buf[256];
                const uint32_t l1 = (uint32_t)eng->ident_str_len[lhs->data];
                if (__builtin_expect(l1 <= 120u, 1))
                {
                    memcpy(buf, eng->str_pool + eng->ident_str_off[lhs->data], l1);
                    uint32_t l2 = 0u;
                    bool ok = false;
                    if (rhs_id && rhs->data < BUSTER_WF_MAX_IDENTS)
                    {
                        l2 = (uint32_t)eng->ident_str_len[rhs->data];
                        if (l2 <= 120u)
                        {
                            memcpy(buf + l1, eng->str_pool + eng->ident_str_off[rhs->data], l2);
                            ok = true;
                        }
                    }
                    else if (rk == WF_TOK_INT)
                    {
                        uint32_t v = rhs->data;
                        uint8_t rev[16];
                        uint32_t rn = 0u;
                        do { rev[rn++] = (uint8_t)('0' + (v % 10u)); v /= 10u; } while (v != 0u);
                        for (uint32_t i = 0u; i < rn; i += 1u) buf[l1 + i] = rev[rn - 1u - i];
                        l2 = rn;
                        ok = true;
                    }
                    if (ok)
                    {
                        const uint32_t total = l1 + l2;
                        const uint64_t bk = wf_pp_intern_baked(eng, buf, total);
                        const uint32_t nid = (uint32_t)bk;
                        const uint8_t nk = (uint8_t)(bk >> 32);
                        result = (WfPpTok){
                              .kind = nk,
                              .len = (uint8_t)(total < 255u ? total : 255u),
                              .flags = lhs->flags & BUSTER_WF_PP_SPACE,
                              .hs_len = 0u,
                              .data = nid,
                              .src_off = lhs->src_off,
                              .hs_off = 0u,
                          };
                        done = true;
                    }
                }
            }
            if (!done)
            {
                uint8_t buf[512 + 64];
                const uint32_t l1 = wf_pp_spell_tok_cold(eng, lhs, buf, 250u);
                const uint32_t l2 = wf_pp_spell_tok_cold(eng, rhs, buf + l1, 250u);
                const uint32_t total = l1 + l2;
                buf[total] = '\0';
                WfPpTok tmp[4];
                const uint32_t nt = wf_pp_lex_buffer_cold(eng, buf, total, lhs->src_off, false, tmp, 4u);
                if (nt > 0u)
                {
                    tmp[0].flags = (uint8_t)((tmp[0].flags & ~BUSTER_WF_PP_SPACE) | (lhs->flags & BUSTER_WF_PP_SPACE));
                    tmp[0].src_off = lhs->src_off;
                    result = tmp[0];
                }
                else
                {
                    result = *lhs;
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// 5. Hide-Set Operations & Iterative Prosser C17 Macro Expander
// ---------------------------------------------------------------------------

static inline bool wf_pp_hs_contains(const WfEngine* eng, const WfPpTok* t, uint32_t id)
{
    bool result;
    bool done = false;
    const uint32_t n = t->hs_len;
    if (n == 0u)
    {
        result = false;
    }
    else
    {
        const uint32_t* const hs = eng->pp_hs_pool + t->hs_off;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            if (hs[i] == id)
            {
                result = true;
                done = true;
                break;
            }
        }
        if (!done)
        {
            result = false;
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static void wf_pp_hs_union_add(WfEngine* eng, uint32_t base_off, uint8_t base_len, uint32_t add_id,
                               uint32_t* out_off, uint8_t* out_len)
{
    bool done = false;
    for (uint32_t i = 0u; i < base_len; i += 1u)
    {
        if (eng->pp_hs_pool[base_off + i] == add_id)
        {
            *out_off = base_off;
            *out_len = base_len;
            done = true;
            break;
        }
    }
    if (!done)
    {
        if (__builtin_expect(base_len >= 63u || eng->pp_hs_used + (uint32_t)base_len + 1u >= eng->pp_hs_cap, 0))
        {
            wf_fail_cold(eng, "macro hide-set pool exhausted");
            *out_off = base_off;
            *out_len = base_len;
        }
        else
        {
            const uint32_t noff = eng->pp_hs_used;
            for (uint32_t i = 0u; i < base_len; i += 1u)
            {
                eng->pp_hs_pool[noff + i] = eng->pp_hs_pool[base_off + i];
            }
            eng->pp_hs_pool[noff + base_len] = add_id;
            eng->pp_hs_used = noff + (uint32_t)base_len + 1u;
            *out_off = noff;
            *out_len = (uint8_t)(base_len + 1u);
        }
    }
}

static inline __attribute__((always_inline)) void wf_pp_hs_union_add_fast(
    WfEngine* eng, uint32_t base_off, uint8_t base_len, uint32_t add_id, uint32_t* out_off, uint8_t* out_len)
{
    if (__builtin_expect(base_len == 0u && eng->pp_hs_used + 1u < eng->pp_hs_cap, 1))
    {
        const uint32_t noff = eng->pp_hs_used;
        eng->pp_hs_pool[noff] = add_id;
        eng->pp_hs_used = noff + 1u;
        *out_off = noff;
        *out_len = 1u;
    }
    else
    {
        wf_pp_hs_union_add(eng, base_off, base_len, add_id, out_off, out_len);
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_hs_union_two(WfEngine* eng, uint32_t a_off, uint8_t a_len, uint32_t b_off, uint8_t b_len,
                               uint32_t* out_off, uint8_t* out_len)
{
    if (a_len == 0u)
    {
        *out_off = b_off;
        *out_len = b_len;
    }
    else
    {
        if (b_len == 0u || (a_off == b_off && a_len == b_len))
        {
            *out_off = a_off;
            *out_len = a_len;
        }
        else
        {
            if (b_len == 1u)
            {
                wf_pp_hs_union_add(eng, a_off, a_len, eng->pp_hs_pool[b_off], out_off, out_len);
            }
            else
            {
                if (a_len == 1u)
                {
                    wf_pp_hs_union_add(eng, b_off, b_len, eng->pp_hs_pool[a_off], out_off, out_len);
                }
                else
                {
                    uint32_t tmp[64];
                    uint32_t n = 0u;
                    for (uint32_t i = 0u; i < a_len && n < 64u; i += 1u) tmp[n++] = eng->pp_hs_pool[a_off + i];
                    bool added = false;
                    for (uint32_t j = 0u; j < b_len && n < 64u; j += 1u)
                    {
                        const uint32_t id = eng->pp_hs_pool[b_off + j];
                        bool dup = false;
                        for (uint32_t i = 0u; i < n; i += 1u) { if (tmp[i] == id) { dup = true; break; } }
                        if (!dup) { tmp[n++] = id; added = true; }
                    }
                    if (!added)
                    {
                        *out_off = a_off;
                        *out_len = a_len;
                    }
                    else
                    {
                        if (__builtin_expect(eng->pp_hs_used + n >= eng->pp_hs_cap, 0))
                        {
                            wf_fail_cold(eng, "macro hide-set pool exhausted");
                            *out_off = a_off;
                            *out_len = a_len;
                        }
                        else
                        {
                            const uint32_t noff = eng->pp_hs_used;
                            memcpy(eng->pp_hs_pool + noff, tmp, (size_t)n * sizeof(uint32_t));
                            eng->pp_hs_used = noff + n;
                            *out_off = noff;
                            *out_len = (uint8_t)n;
                        }
                    }
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_hs_intersect_add(WfEngine* eng, uint32_t a_off, uint8_t a_len, uint32_t b_off, uint8_t b_len,
                                   uint32_t add_id, uint32_t* out_off, uint8_t* out_len)
{
    uint32_t tmp[64];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < a_len && n < 63u; i += 1u)
    {
        const uint32_t id = eng->pp_hs_pool[a_off + i];
        for (uint32_t j = 0u; j < b_len; j += 1u)
        {
            if (eng->pp_hs_pool[b_off + j] == id)
            {
                tmp[n++] = id;
                break;
            }
        }
    }
    bool dup = false;
    for (uint32_t i = 0u; i < n; i += 1u) { if (tmp[i] == add_id) { dup = true; break; } }
    if (!dup && n < 64u) tmp[n++] = add_id;
    if (__builtin_expect(eng->pp_hs_used + n >= eng->pp_hs_cap, 0))
    {
        wf_fail_cold(eng, "macro hide-set pool exhausted");
        *out_off = 0u;
        *out_len = 0u;
    }
    else
    {
        const uint32_t noff = eng->pp_hs_used;
        memcpy(eng->pp_hs_pool + noff, tmp, (size_t)n * sizeof(uint32_t));
        eng->pp_hs_used = noff + n;
        *out_off = noff;
        *out_len = (uint8_t)n;
    }
}

static inline __attribute__((always_inline)) void wf_pp_hs_intersect_add_fast(
    WfEngine* eng, uint32_t a_off, uint8_t a_len, uint32_t b_off, uint8_t b_len,
    uint32_t add_id, uint32_t* out_off, uint8_t* out_len)
{
    if (__builtin_expect((a_len == 0u || b_len == 0u) && eng->pp_hs_used + 1u < eng->pp_hs_cap, 1))
    {
        const uint32_t noff = eng->pp_hs_used;
        eng->pp_hs_pool[noff] = add_id;
        eng->pp_hs_used = noff + 1u;
        *out_off = noff;
        *out_len = 1u;
    }
    else
    {
        if (__builtin_expect(a_off == b_off && a_len == b_len, 1))
        {
            wf_pp_hs_union_add(eng, a_off, a_len, add_id, out_off, out_len);
        }
        else
        {
            if (a_len == 1u && b_len == 1u && eng->pp_hs_used + 2u < eng->pp_hs_cap)
            {
                const uint32_t a0 = eng->pp_hs_pool[a_off];
                const uint32_t b0 = eng->pp_hs_pool[b_off];
                const uint32_t noff = eng->pp_hs_used;
                if (a0 == b0 && a0 != add_id)
                {
                    eng->pp_hs_pool[noff] = a0;
                    eng->pp_hs_pool[noff + 1u] = add_id;
                    eng->pp_hs_used = noff + 2u;
                    *out_off = noff;
                    *out_len = 2u;
                }
                else
                {
                    eng->pp_hs_pool[noff] = add_id;
                    eng->pp_hs_used = noff + 1u;
                    *out_off = noff;
                    *out_len = 1u;
                }
            }
            else
            {
                wf_pp_hs_intersect_add(eng, a_off, a_len, b_off, b_len, add_id, out_off, out_len);
            }
        }
    }
}

// Fast inline token-paste for common IDENT##IDENT, IDENT##INT, and INT##(U|L|UL|LL|ULL) pairs!
static inline bool wf_pp_paste_pair_fast(
    WfEngine* eng, uint8_t ck, uint8_t cl, uint32_t cd, uint8_t rk, uint8_t rl, uint32_t rd,
    uint8_t* out_k, uint8_t* out_l, uint32_t* out_d)
{
    bool result;
    bool done = false;
    (void)cl;
    (void)rl;
    const bool l_id = (ck == WF_TOK_IDENT || (ck >= WF_TOK_KW_FIRST && ck <= WF_TOK_KW_LAST));
    const bool r_id = (rk == WF_TOK_IDENT || (rk >= WF_TOK_KW_FIRST && rk <= WF_TOK_KW_LAST));
    if (__builtin_expect(l_id && cd < BUSTER_WF_MAX_IDENTS, 1))
    {
        if (__builtin_expect(r_id && rd < BUSTER_WF_MAX_IDENTS, 1))
        {
            const uint32_t l1 = (uint32_t)eng->ident_str_len[cd];
            const uint32_t l2 = (uint32_t)eng->ident_str_len[rd];
            const uint32_t tot = l1 + l2;
            if (__builtin_expect(l1 <= 64u && l2 <= 64u, 1))
            {
                uint8_t buf[128] __attribute__((aligned(64)));
                _mm512_storeu_si512((void*)buf, _mm512_loadu_si512((const void*)(eng->str_pool + eng->ident_str_off[cd])));
                _mm512_storeu_si512((void*)(buf + l1), _mm512_loadu_si512((const void*)(eng->str_pool + eng->ident_str_off[rd])));
                const uint64_t bk = wf_pp_intern_baked(eng, buf, tot);
                *out_d = (uint32_t)bk;
                *out_k = (uint8_t)(bk >> 32);
                *out_l = (uint8_t)tot;
                result = true;
                done = true;
            }
            else
            {
                if (tot <= 128u)
                {
                    uint8_t buf[128];
                    memcpy(buf, eng->str_pool + eng->ident_str_off[cd], l1);
                    memcpy(buf + l1, eng->str_pool + eng->ident_str_off[rd], l2);
                    const uint64_t bk = wf_pp_intern_baked(eng, buf, tot);
                    *out_d = (uint32_t)bk;
                    *out_k = (uint8_t)(bk >> 32);
                    *out_l = (uint8_t)tot;
                    result = true;
                    done = true;
                }
            }
        }
        else if (rk == WF_TOK_INT)
        {
            const uint32_t l1 = (uint32_t)eng->ident_str_len[cd];
            if (l1 <= 112u)
            {
                uint8_t buf[128];
                memcpy(buf, eng->str_pool + eng->ident_str_off[cd], l1);
                uint8_t dig[12];
                uint32_t nd = 0u;
                uint32_t v = rd;
                do { dig[nd++] = (uint8_t)('0' + (v % 10u)); v /= 10u; } while (v != 0u);
                for (uint32_t j = 0u; j < nd; j += 1u) buf[l1 + j] = dig[nd - 1u - j];
                const uint32_t tot = l1 + nd;
                const uint64_t bk = wf_pp_intern_baked(eng, buf, tot);
                *out_d = (uint32_t)bk;
                *out_k = (uint8_t)(bk >> 32);
                *out_l = (uint8_t)tot;
                result = true;
                done = true;
            }
        }
    }
    else if (ck == WF_TOK_INT && r_id && rd < BUSTER_WF_MAX_IDENTS)
    {
        const uint32_t l2 = (uint32_t)eng->ident_str_len[rd];
        if (l2 >= 1u && l2 <= 3u)
        {
            const uint8_t* const sp = eng->str_pool + eng->ident_str_off[rd];
            uint32_t u_cnt = 0u;
            uint32_t l_cnt = 0u;
            bool ok_suf = true;
            for (uint32_t j = 0u; j < l2; j += 1u)
            {
                const uint8_t ch = sp[j];
                if (ch == 'u' || ch == 'U') u_cnt += 1u;
                else if (ch == 'l' || ch == 'L') l_cnt += 1u;
                else { ok_suf = false; break; }
            }
            if (ok_suf && u_cnt <= 1u && l_cnt <= 2u &&
                !(l_cnt == 2u && u_cnt == 1u && (sp[1] == 'u' || sp[1] == 'U')) &&
                eng->i64_count < BUSTER_WF_MAX_I64_POOL)
            {
                const bool is_u = (u_cnt != 0u);
                const uint64_t val = (uint64_t)cd;
                const bool is_l = (l_cnt != 0u);
                const uint32_t ty = is_l ? wf_ty_scalar(3u, is_u) : wf_ty_scalar(2u, true);
                const uint32_t idx = eng->i64_count++;
                eng->i64_pool[idx] = val;
                eng->i64_type[idx] = ty;
                eng->i64_is_ll[idx] = (l_cnt >= 2u) ? 1u : 0u;
                *out_k = WF_TOK_INT64;
                *out_l = (uint8_t)(cl + l2);
                *out_d = idx;
                result = true;
                done = true;
            }
        }
    }
    if (!done)
    {
        result = false;
    }
    return result;
}

BUSTER_WF_WARM_FE static void wf_pp_classify_plain_body_cold(WfEngine* eng, WfMacro* mac, uint32_t mac_gen);
BUSTER_WF_WARM_FE static void wf_pp_classify_func_d2_cold(WfEngine* eng, WfMacro* mac, uint32_t mac_gen, bool allow_flatten);
BUSTER_WF_WARM_FE static bool wf_pp_exec_paste_template_stream_cold(
    WfEngine* eng, const WfMacro* mac, uint32_t mid,
    const WfPpTok* scratch, const uint32_t* arg_start, const uint32_t* arg_len,
    uint8_t inv_flags, uint32_t inv_soff, bool next_is_lparen,
    WfPpTok* out_toks, uint32_t* io_oc, uint32_t out_cap);

static inline bool wf_pp_mac_has_va_paste(const WfEngine* eng, const WfMacro* mac)
{
    bool result;
    bool done = false;
    if (__builtin_expect((mac->flags & (BUSTER_WF_MAC_HAS_PASTE | BUSTER_WF_MAC_VARIADIC)) !=
                             (BUSTER_WF_MAC_HAS_PASTE | BUSTER_WF_MAC_VARIADIC),
                         1))
    {
        result = false;
    }
    else
    {
        if ((mac->flags & BUSTER_WF_MAC_GNU_VA) != 0u || mac->param_count == 0u)
        {
            result = true;
        }
        else
        {
            const uint32_t va_pid = (uint32_t)(mac->param_count - 1u);
            const uint32_t ts = mac->tok_start;
            const uint32_t tc = mac->tok_count;
            for (uint32_t i = 0u; i < tc; i += 1u)
            {
                if (eng->pp_tok_kind[ts + i] == WF_TOK_PP_PARAM && eng->pp_tok_data[ts + i] == va_pid &&
                    (eng->pp_tok_flags[ts + i] & BUSTER_WF_PP_PARAM_RAW) != 0u)
                {
                    result = true;
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                result = false;
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint32_t wf_pp_build_quoted_file_cold(WfEngine* eng, WfIncFrame* fr)
{
    uint8_t buf[512];
    uint32_t w = 0u;
    buf[w++] = '"';
    const uint8_t* const p = eng->src_arena + fr->virt_file_off;
    for (uint32_t i = 0u; i < fr->virt_file_len && w + 4u < sizeof(buf); i += 1u)
    {
        if (p[i] == '\\' || p[i] == '"') buf[w++] = '\\';
        buf[w++] = p[i];
    }
    buf[w++] = '"';
    const uint32_t soff = wf_src_arena_copy_literal_cold(eng, buf, w, 0u);
    fr->quoted_file_off = soff;
    fr->quoted_file_len = w;
    fr->quoted_file_virt_off = fr->virt_file_off;
    fr->quoted_file_virt_len = fr->virt_file_len;
    return soff;
}

static inline uint32_t wf_pp_get_quoted_file(WfEngine* eng, uint32_t depth, uint8_t* out_tok_len)
{
    WfIncFrame* const fr = &eng->inc_stack[depth];
    if (__builtin_expect(fr->quoted_file_len == 0u || fr->quoted_file_virt_off != fr->virt_file_off ||
                             fr->quoted_file_virt_len != fr->virt_file_len, 0))
    {
        (void)wf_pp_build_quoted_file_cold(eng, fr);
    }
    *out_tok_len = (uint8_t)(fr->quoted_file_len < 255u ? fr->quoted_file_len : 255u);
    return fr->quoted_file_off;
}

BUSTER_WF_WARM_FE
static WfPpTok wf_pp_eval_dynamic_cold(WfEngine* eng, const WfMacro* m, const WfPpTok* inv)
{
    WfPpTok out;
    memset(&out, 0, sizeof(out));
    out.flags = inv->flags & BUSTER_WF_PP_SPACE;
    out.src_off = inv->src_off;
    if (m->dyn_kind == 1u)
    {
        // __LINE__
        const int32_t ln = wf_pp_line_at_off_cold(eng, inv->src_off);
        out.kind = WF_TOK_INT;
        out.data = (uint32_t)ln;
        out.len = 4u;
    }
    else if (m->dyn_kind == 2u || m->dyn_kind == 6u)
    {
        // __FILE__ / __BASE_FILE__ (cached per WfIncFrame — O(1), zero arena bloat!)
        uint8_t flen = 0u;
        eng->pp_dyn_unit_bound |= m->dyn_kind == 6u;
        const uint32_t soff = wf_pp_get_quoted_file(eng, m->dyn_kind == 6u ? 0u : eng->inc_depth, &flen);
        out.kind = WF_TOK_STR;
        out.data = soff;
        out.len = flen;
    }
    else if (m->dyn_kind == 3u)
    {
        // __COUNTER__
        out.kind = WF_TOK_INT;
        out.data = eng->pp_counter++;
        out.len = 4u;
    }
    else if (m->dyn_kind == 4u)
    {
        eng->pp_dyn_unit_bound = true;
        static const char* const mon[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        const time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        char dbuf[32];
        const int dlen = snprintf(dbuf, sizeof(dbuf), "\"%s %2d %04d\"", mon[(unsigned)tmv.tm_mon % 12u], tmv.tm_mday, tmv.tm_year + 1900);
        const uint32_t ulen = dlen > 0 ? (uint32_t)dlen : 13u;
        out.kind = WF_TOK_STR;
        out.data = wf_src_arena_copy_literal_cold(eng, (const uint8_t*)dbuf, ulen, 0u);
        out.len = (uint8_t)ulen;
    }
    else
    {
        eng->pp_dyn_unit_bound = true;
        const time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        char tbuf[32];
        const int tlen = snprintf(tbuf, sizeof(tbuf), "\"%02d:%02d:%02d\"", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
        const uint32_t ulen = tlen > 0 ? (uint32_t)tlen : 10u;
        out.kind = WF_TOK_STR;
        out.data = wf_src_arena_copy_literal_cold(eng, (const uint8_t*)tbuf, ulen, 0u);
        out.len = (uint8_t)ulen;
    }
    return out;
}

// Non-recursive iterative Prosser C17 macro expander (supports arbitrary nesting via explicit frame stack!).
typedef struct WfPpExpFrame WfPpExpFrame;
struct WfPpExpFrame
{
    uint32_t in_base;
    uint32_t in_sp;
    uint32_t out_base;
    uint32_t out_cnt;
    uint32_t subst_base;
    uint32_t macro_id;
    uint32_t hs_off;
    uint8_t hs_len;
    uint8_t inv_flags;
    uint32_t inv_src_off;
    uint16_t cur_body_i;
    uint16_t arg_count;
    uint32_t arg_tok_base;
    uint32_t arg_start[64];
    uint32_t arg_len[64];
    bool is_prescan;
};

BUSTER_WF_WARM_FE
static uint32_t wf_pp_expand_stream_cold(
    WfEngine* eng, const WfPpTok* in_toks, uint32_t in_count,
    WfPpTok* out_toks, uint32_t out_cap, bool allow_defer, uint32_t* out_deferred_stk_cnt)
{
    if (out_deferred_stk_cnt != NULL) *out_deferred_stk_cnt = 0u;
    uint32_t result = 0u;
    if (in_count != 0u)
    {
        WfPpTok* const stk = eng->pp_work_in;
        const uint32_t stk_cap = eng->pp_work_cap;
        WfPpTok* const scratch = eng->pp_work_out;
        const uint32_t scr_cap = eng->pp_work_cap;

        // Reset transient hide-set pool per top-level expansion call.
        eng->pp_hs_used = 0u;
        eng->pp_stream_saw_dynamic = false;
        eng->pp_stream_saw_paste = false;

        WfPpExpFrame frames[16];
        uint32_t fp = 0u;

        // Frame 0 = top-level expansion: push in_toks in reverse order onto stk[0..in_count).
        const uint32_t init_n = in_count < stk_cap ? in_count : stk_cap;
        for (uint32_t i = 0u; i < init_n; i += 1u)
        {
            stk[i] = in_toks[init_n - 1u - i];
        }
        frames[0].in_base = 0u;
        frames[0].in_sp = init_n;
        frames[0].out_base = 0u;
        frames[0].out_cnt = 0u;
        frames[0].subst_base = 0u;
        frames[0].macro_id = 0u;
        frames[0].hs_off = 0u;
        frames[0].hs_len = 0u;
        frames[0].inv_flags = 0u;
        frames[0].inv_src_off = 0u;
        frames[0].cur_body_i = 0u;
        frames[0].arg_count = 0u;
        frames[0].arg_tok_base = 0u;
        frames[0].is_prescan = false;

        uint32_t scr_used = 0u;

        for (;;)
        {
            WfPpExpFrame* const fr = &frames[fp];

            // If we are in the middle of substituting a function-like macro's body (after returning from a param prescan):
            if (fr->macro_id != 0u)
            {
                const WfMacro* const m = &eng->macros[eng->macro_of_ident[fr->macro_id]];
                const uint32_t bstart = m->tok_start;
                const uint32_t bcount = m->tok_count;
                const uint8_t* const bks = eng->pp_tok_kind + bstart;
                const uint8_t* const bls = eng->pp_tok_len + bstart;
                const uint8_t* const bfls = eng->pp_tok_flags + bstart;
                const uint32_t* const bds = eng->pp_tok_data + bstart;
                const uint64_t* const mac_bits = eng->is_macro_bits;
                const uint64_t kw1_mask = (UINT64_C(1) << (BUSTER_WF_KW_COUNT - 63u)) - 1u;
                const bool kw_mac = (((mac_bits[0] & ~UINT64_C(1)) | (mac_bits[1] & kw1_mask)) != 0u);
                const uint32_t inv_soff = fr->inv_src_off;
                uint32_t cur_bi = fr->cur_body_i;
                uint32_t su = scr_used;
                bool paused_for_prescan = false;

                while (cur_bi < bcount)
                {
                    const uint32_t bi = cur_bi++;
                    const uint8_t tk = bks[bi];
                    const uint8_t tfl = bfls[bi];
                    const uint32_t td = bds[bi];

                    if (tk == WF_TOK_PP_PARAM)
                    {
                        const uint32_t pi = td;
                        const uint32_t as = pi < fr->arg_count ? fr->arg_start[pi] : 0u;
                        const uint32_t al = pi < fr->arg_count ? fr->arg_len[pi] : 0u;

                        bool prescan = false;
                        if ((tfl & BUSTER_WF_PP_PARAM_STR) != 0u)
                        {
                            if (su < scr_cap)
                            {
                                scratch[su++] = wf_pp_stringify_cold(eng, scratch + as, al, inv_soff, tfl & BUSTER_WF_PP_SPACE);
                            }
                        }
                        else if ((tfl & BUSTER_WF_PP_PARAM_RAW) != 0u)
                        {
                            const bool is_gnu_va_comma = (m->flags & BUSTER_WF_MAC_VARIADIC) != 0u &&
                                                         pi == (uint32_t)m->param_count - 1u &&
                                                         su >= fr->subst_base + 2u &&
                                                         scratch[su - 1u].kind == WF_TOK_PP_PASTE &&
                                                         scratch[su - 2u].kind == WF_TOK_COMMA;
                            if (al == 0u)
                            {
                                // GNU `, ## __VA_ARGS__` comma elision:
                                if (is_gnu_va_comma)
                                {
                                    su -= 2u;
                                }
                                else if (su < scr_cap)
                                {
                                    WfPpTok pm = { .kind = WF_TOK_PP_PLACEMARKER, .len = 0u, .flags = tfl & BUSTER_WF_PP_SPACE, .hs_len = 0u, .data = 0u, .src_off = inv_soff, .hs_off = 0u };
                                    scratch[su++] = pm;
                                }
                                continue;
                            }
                            if (is_gnu_va_comma)
                            {
                                // Non-empty GNU `, ## __VA_ARGS__`: discard `##`, keep `,`, and prescan unless followed by `##`!
                                su -= 1u;
                                const bool followed_by_paste = (cur_bi < bcount && bks[cur_bi] == WF_TOK_PP_PASTE);
                                prescan = !followed_by_paste;
                            }
                            const uint32_t cp = (su + al <= scr_cap) ? al : (scr_cap - su);
                            if (!prescan && cp > 0u)
                            {
                                memcpy(scratch + su, scratch + as, (size_t)cp * sizeof(WfPpTok));
                                scratch[su].flags = (uint8_t)((scratch[su].flags & ~BUSTER_WF_PP_SPACE) | (tfl & BUSTER_WF_PP_SPACE));
                                su += cp;
                            }
                        }
                        else
                        {
                            prescan = true;
                        }
                        if (prescan)
                        {
                            // Normal parameter: C17 prescan argument tokens first!
                            if (al > 0u)
                            {
                                bool has_mac = false;
                                for (uint32_t k = 0u; k < al; k += 1u)
                                {
                                    if (scratch[as + k].kind == WF_TOK_MACRO_IDENT) { has_mac = true; break; }
                                }
                                if (!has_mac || fp + 1u >= 16u)
                                {
                                    const uint32_t cp = (su + al <= scr_cap) ? al : (scr_cap - su);
                                    if (cp > 0u)
                                    {
                                        memcpy(scratch + su, scratch + as, (size_t)cp * sizeof(WfPpTok));
                                        scratch[su].flags = (uint8_t)((scratch[su].flags & ~BUSTER_WF_PP_SPACE) | (tfl & BUSTER_WF_PP_SPACE));
                                        su += cp;
                                    }
                                }
                                else
                                {
                                    // Push a prescan child frame onto frames[fp + 1]!
                                    const uint32_t child_in_base = fr->in_sp;
                                    if (child_in_base + al <= stk_cap)
                                    {
                                        for (uint32_t k = 0u; k < al; k += 1u)
                                        {
                                            stk[child_in_base + k] = scratch[as + al - 1u - k];
                                        }
                                        fp += 1u;
                                        frames[fp].in_base = child_in_base;
                                        frames[fp].in_sp = child_in_base + al;
                                        frames[fp].out_base = su;
                                        frames[fp].out_cnt = 0u;
                                        frames[fp].subst_base = 0u;
                                        frames[fp].macro_id = 0u;
                                        frames[fp].hs_off = 0u;
                                        frames[fp].hs_len = 0u;
                                        frames[fp].inv_flags = tfl & BUSTER_WF_PP_SPACE;
                                        frames[fp].inv_src_off = 0u;
                                        frames[fp].cur_body_i = 0u;
                                        frames[fp].arg_count = 0u;
                                        frames[fp].arg_tok_base = 0u;
                                        frames[fp].is_prescan = true;
                                        paused_for_prescan = true;
                                        break;
                                    }
                                }
                            }
                        }
                        continue;
                    }

                    // Non-param body token (including WF_TOK_PP_PASTE):
                    if (__builtin_expect(su < scr_cap, 1))
                    {
                        uint8_t out_k = tk;
                        if (__builtin_expect(!kw_mac, 1))
                        {
                            const uint32_t safe_id = (tk == WF_TOK_IDENT && td < BUSTER_WF_MAX_IDENTS) ? td : 0u;
                            if (((mac_bits[safe_id >> 6] >> (safe_id & 63u)) & 1u) != 0u) out_k = WF_TOK_MACRO_IDENT;
                        }
                        else if (tk == WF_TOK_IDENT || (tk >= WF_TOK_KW_FIRST && tk <= WF_TOK_KW_LAST))
                        {
                            if (td < BUSTER_WF_MAX_IDENTS && (((mac_bits[td >> 6] >> (td & 63u)) & 1u) != 0u))
                            {
                                out_k = WF_TOK_MACRO_IDENT;
                            }
                        }
                        scratch[su++] = (WfPpTok){
                            .kind = out_k,
                            .len = bls[bi],
                            .flags = (uint8_t)(tfl & BUSTER_WF_PP_SPACE),
                            .hs_len = 0u,
                            .data = td,
                            .src_off = inv_soff,
                            .hs_off = 0u,
                        };
                    }
                }
                fr->cur_body_i = cur_bi;
                scr_used = su;

                if (paused_for_prescan) continue;

                // Body substitution complete! Only run ## pasting pass when macro actually uses ##!
                uint32_t w = scr_used;
                if (__builtin_expect((m->flags & BUSTER_WF_MAC_HAS_PASTE) != 0u, 0))
                {
                    eng->pp_stream_saw_paste = true;
                    w = fr->subst_base;
                    uint32_t r = fr->subst_base;
                    while (r < scr_used)
                    {
                        if (r + 1u < scr_used && scratch[r + 1u].kind == WF_TOK_PP_PASTE)
                        {
                            WfPpTok cur = scratch[r];
                            r += 1u;
                            while (r + 1u < scr_used && scratch[r].kind == WF_TOK_PP_PASTE)
                            {
                                cur = wf_pp_paste_pair_cold(eng, &cur, &scratch[r + 1u]);
                                r += 2u;
                            }
                            if (cur.kind != WF_TOK_PP_PLACEMARKER) scratch[w++] = cur;
                        }
                        else
                        {
                            if (scratch[r].kind != WF_TOK_PP_PLACEMARKER && scratch[r].kind != WF_TOK_PP_PASTE)
                            {
                                scratch[w++] = scratch[r];
                            }
                            r += 1u;
                        }
                    }
                }

                const uint32_t sub_cnt = w - fr->subst_base;
                if (sub_cnt > 0u)
                {
                    scratch[fr->subst_base].flags = (uint8_t)((scratch[fr->subst_base].flags & ~BUSTER_WF_PP_SPACE) | (fr->inv_flags & BUSTER_WF_PP_SPACE));
                    bool any_live = false;
                    const uint32_t sb = fr->subst_base;
                    if (!fr->is_prescan)
                    {
                        for (uint32_t k = 0u; k < sub_cnt; k += 1u)
                        {
                            if (scratch[sb + k].kind == WF_TOK_MACRO_IDENT) { any_live = true; break; }
                        }
                        if (!any_live)
                        {
                            const uint32_t avail = fr->out_cnt < out_cap ? (out_cap - fr->out_cnt) : 0u;
                            const uint32_t cp = sub_cnt < avail ? sub_cnt : avail;
                            if (cp > 0u)
                            {
                                memcpy(out_toks + fr->out_cnt, scratch + sb, (size_t)cp * sizeof(WfPpTok));
                                fr->out_cnt += cp;
                            }
                            scr_used = fr->arg_tok_base;
                            fr->macro_id = 0u;
                            continue;
                        }
                    }
                    else
                    {
                        for (uint32_t k = 0u; k < sub_cnt; k += 1u)
                        {
                            const uint8_t sk = scratch[sb + k].kind;
                            if (sk == WF_TOK_MACRO_IDENT || sk == WF_TOK_RPAREN) { any_live = true; break; }
                        }
                        if (!any_live)
                        {
                            const uint32_t dst_off = fr->out_base + fr->out_cnt;
                            const uint32_t avail = dst_off < scr_cap ? (scr_cap - dst_off) : 0u;
                            const uint32_t cp = sub_cnt < avail ? sub_cnt : avail;
                            if (cp > 0u)
                            {
                                memmove(scratch + dst_off, scratch + sb, (size_t)cp * sizeof(WfPpTok));
                                fr->out_cnt += cp;
                            }
                            scr_used = fr->out_base + fr->out_cnt;
                            fr->macro_id = 0u;
                            continue;
                        }
                    }
                    const __m128i v_clear_hs = _mm_setr_epi32(0x00ffffff, -1, -1, 0);
                    const __m128i v_fr_hs = _mm_setr_epi32((int)((uint32_t)fr->hs_len << 24), 0, 0, (int)fr->hs_off);
                    uint32_t sp_w = fr->in_sp;
                    const uint32_t push_n = (sp_w + sub_cnt <= stk_cap) ? sub_cnt : (sp_w < stk_cap ? (stk_cap - sp_w) : 0u);
                    uint32_t last_in_off = UINT32_MAX;
                    uint8_t last_in_len = 0u;
                    uint32_t last_u_off = 0u;
                    uint8_t last_u_len = 0u;
                    for (uint32_t k = 0u; k < push_n; k += 1u)
                    {
                        const WfPpTok* const src_t = &scratch[sb + sub_cnt - 1u - k];
                        const uint8_t shl = src_t->hs_len;
                        const uint8_t sk = src_t->kind;
                        if (__builtin_expect(shl == 0u || (sk != WF_TOK_MACRO_IDENT && sk != WF_TOK_RPAREN), 1))
                        {
                            const __m128i vt = _mm_and_si128(_mm_loadu_si128((const __m128i*)src_t), v_clear_hs);
                            _mm_storeu_si128((__m128i*)(stk + sp_w), _mm_or_si128(vt, v_fr_hs));
                            sp_w += 1u;
                            continue;
                        }
                        WfPpTok st;
                        _mm_storeu_si128((__m128i*)&st, _mm_loadu_si128((const __m128i*)src_t));
                        if (fr->hs_len != 0u && !(st.hs_off == fr->hs_off && st.hs_len == fr->hs_len))
                        {
                            if (__builtin_expect(st.hs_off == last_in_off && st.hs_len == last_in_len, 1))
                            {
                                st.hs_off = last_u_off;
                                st.hs_len = last_u_len;
                            }
                            else
                            {
                                uint32_t noff = 0u;
                                uint8_t nlen = 0u;
                                wf_pp_hs_union_two(eng, st.hs_off, st.hs_len, fr->hs_off, fr->hs_len, &noff, &nlen);
                                last_in_off = st.hs_off;
                                last_in_len = st.hs_len;
                                last_u_off = noff;
                                last_u_len = nlen;
                                st.hs_off = noff;
                                st.hs_len = nlen;
                            }
                        }
                        _mm_storeu_si128((__m128i*)(stk + sp_w), _mm_loadu_si128((const __m128i*)&st));
                        sp_w += 1u;
                    }
                    fr->in_sp = sp_w;
                }

                // Reclaim arg & subst scratch space and resume expanding fr's input stack!
                scr_used = fr->arg_tok_base;
                fr->macro_id = 0u;
                continue;
            }

            // Tight 16-byte XMM non-macro drain loop (eliminates 4B partial-STLF stalls + per-token outer-loop dispatch!):
            {
                uint32_t sp = fr->in_sp;
                const uint32_t ib = fr->in_base;
                if (!fr->is_prescan)
                {
                    uint32_t oc = fr->out_cnt;
                    while (sp > ib && stk[sp - 1u].kind != WF_TOK_MACRO_IDENT)
                    {
                        sp -= 1u;
                        if (__builtin_expect(oc < out_cap, 1))
                        {
                            _mm_storeu_si128((__m128i*)(out_toks + oc), _mm_loadu_si128((const __m128i*)(stk + sp)));
                            oc += 1u;
                        }
                    }
                    fr->out_cnt = oc;
                }
                else
                {
                    uint32_t oc = fr->out_base + fr->out_cnt;
                    while (sp > ib && stk[sp - 1u].kind != WF_TOK_MACRO_IDENT)
                    {
                        sp -= 1u;
                        if (__builtin_expect(oc < scr_cap, 1))
                        {
                            _mm_storeu_si128((__m128i*)(scratch + oc), _mm_loadu_si128((const __m128i*)(stk + sp)));
                            oc += 1u;
                        }
                    }
                    fr->out_cnt = oc - fr->out_base;
                    if (oc > scr_used) scr_used = oc;
                }
                fr->in_sp = sp;
            }

            // Main token loop for current frame fr:
            if (fr->in_sp <= fr->in_base)
            {
                if (fp == 0u) break;
                // Finish prescan child frame: its output is already sitting at scratch[fr->out_base .. fr->out_base + fr->out_cnt)!
                if (fr->out_cnt > 0u)
                {
                    scratch[fr->out_base].flags = (uint8_t)((scratch[fr->out_base].flags & ~BUSTER_WF_PP_SPACE) | (fr->inv_flags & BUSTER_WF_PP_SPACE));
                }
                scr_used = fr->out_base + fr->out_cnt;
                fp -= 1u;
                continue;
            }

            WfPpTok tok = stk[--fr->in_sp];
            if (tok.kind == WF_TOK_MACRO_IDENT)
            {
                const uint32_t id = tok.data;
                const uint32_t mid = (id < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
                                         ? eng->macro_of_ident[id]
                                         : 0u;
                if (mid == 0u || (tok.flags & BUSTER_WF_PP_NO_EXPAND) != 0u || wf_pp_hs_contains(eng, &tok, id))
                {
                    tok.kind = wf_pp_base_kind_for_id(id);
                    tok.flags |= BUSTER_WF_PP_NO_EXPAND;
                    if (fr->is_prescan)
                    {
                        if (fr->out_base + fr->out_cnt < scr_cap)
                        {
                            scratch[fr->out_base + fr->out_cnt++] = tok;
                            scr_used = fr->out_base + fr->out_cnt;
                        }
                    }
                    else
                    {
                        if (fr->out_cnt < out_cap) out_toks[fr->out_cnt++] = tok;
                    }
                    continue;
                }

                WfMacro* const m = wf_pp_get_macro(eng, mid);
                if (m->mac_kind == WF_MAC_EMPTY) continue;

                if (m->mac_kind == WF_MAC_DYNAMIC)
                {
                    eng->pp_stream_saw_dynamic = true;
                    const WfPpTok dt = wf_pp_eval_dynamic_cold(eng, m, &tok);
                    if (fr->is_prescan)
                    {
                        if (fr->out_base + fr->out_cnt < scr_cap)
                        {
                            scratch[fr->out_base + fr->out_cnt++] = dt;
                            scr_used = fr->out_base + fr->out_cnt;
                        }
                    }
                    else
                    {
                        if (fr->out_cnt < out_cap) out_toks[fr->out_cnt++] = dt;
                    }
                    continue;
                }

                if (m->mac_kind == WF_MAC_SINGLE)
                {
                    if (!fr->is_prescan && !eng->hdr_rec_active && eng->pp_dep_capture_on == 0u &&
                        tok.hs_len == 0u && m->cached_mode == 5u && wf_pp_plan_valid(eng, mid, m, eng->pp_macro_gen))
                    {
                        const uint32_t fstart = m->param_start;
                        const uint32_t fcount = (uint32_t)m->cached_need;
                        uint32_t oc = fr->out_cnt;
                        for (uint32_t k = 0u; k < fcount && oc < out_cap; k += 1u)
                        {
                            const uint32_t ti = fstart + k;
                            out_toks[oc++] = (WfPpTok){
                                .kind = eng->pp_tok_kind[ti],
                                .len = eng->pp_tok_len[ti],
                                .flags = (uint8_t)(k == 0u ? (tok.flags & BUSTER_WF_PP_SPACE) : (eng->pp_tok_flags[ti] & BUSTER_WF_PP_SPACE)),
                                .hs_len = 0u,
                                .data = eng->pp_tok_data[ti],
                                .src_off = tok.src_off,
                                .hs_off = 0u,
                            };
                        }
                        fr->out_cnt = oc;
                        continue;
                    }
                    WfPpTok st = {
                        .kind = m->single_kind,
                        .len = m->single_len,
                        .flags = tok.flags & BUSTER_WF_PP_SPACE,
                        .hs_len = 0u,
                        .data = m->single_data,
                        .src_off = tok.src_off,
                        .hs_off = 0u,
                    };
                    if (st.kind == WF_TOK_IDENT || (st.kind >= WF_TOK_KW_FIRST && st.kind <= WF_TOK_KW_LAST))
                    {
                        if (st.data < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[st.data >> 6] >> (st.data & 63u)) & 1u) != 0u))
                        {
                            st.kind = WF_TOK_MACRO_IDENT;
                            wf_pp_hs_union_add_fast(eng, tok.hs_off, tok.hs_len, id, &st.hs_off, &st.hs_len);
                            if (fr->in_sp < stk_cap) stk[fr->in_sp++] = st;
                            continue;
                        }
                    }
                    if (fr->is_prescan)
                    {
                        if (fr->out_base + fr->out_cnt < scr_cap)
                        {
                            scratch[fr->out_base + fr->out_cnt++] = st;
                            scr_used = fr->out_base + fr->out_cnt;
                        }
                    }
                    else
                    {
                        if (fr->out_cnt < out_cap) out_toks[fr->out_cnt++] = st;
                    }
                    continue;
                }

                if (m->mac_kind == WF_MAC_OBJECT)
                {
                    WfPpTok* const obj_dst = fr->is_prescan ? (scratch + fr->out_base) : out_toks;
                    const uint32_t obj_cap = fr->is_prescan ? (scr_cap - fr->out_base) : out_cap;
                    if (!eng->hdr_rec_active && eng->pp_dep_capture_on == 0u &&
                        m->cached_mode == 5u && wf_pp_plan_valid(eng, mid, m, eng->pp_macro_gen) &&
                        wf_pp_plan_hs_disjoint(eng, mid, tok.hs_off, tok.hs_len))
                    {
                        const uint32_t fstart = m->param_start;
                        const uint32_t fcount = (uint32_t)m->cached_need;
                        uint32_t oc = fr->out_cnt;
                        if (oc + fcount <= obj_cap)
                        {
                            for (uint32_t k = 0u; k < fcount; k += 1u)
                            {
                                const uint32_t ti = fstart + k;
                                obj_dst[oc++] = (WfPpTok){
                                    .kind = eng->pp_tok_kind[ti],
                                    .len = eng->pp_tok_len[ti],
                                    .flags = (uint8_t)(k == 0u ? (tok.flags & BUSTER_WF_PP_SPACE) : (eng->pp_tok_flags[ti] & BUSTER_WF_PP_SPACE)),
                                    .hs_len = 0u,
                                    .data = eng->pp_tok_data[ti],
                                    .src_off = tok.src_off,
                                    .hs_off = 0u,
                                };
                            }
                            fr->out_cnt = oc;
                            if (fr->is_prescan && scr_used < fr->out_base + oc) scr_used = fr->out_base + oc;
                            continue;
                        }
                    }
                    const uint32_t bstart = m->tok_start;
                    const uint32_t bcount = m->tok_count;
                    if ((m->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u)
                    {
                        if (eng->pp_dep_capture_on == 0u && bcount > 0u && bcount <= 2048u)
                        {
                            const uint32_t mgen = eng->pp_macro_gen;
                            if (m->cached_mode == 0u || (m->cached_mode == 1u && !wf_pp_plan_valid(eng, mid, m, mgen)))
                            {
                                wf_pp_classify_plain_body_cold(eng, m, mgen);
                            }
                            if (m->cached_mode == 1u && wf_pp_plan_valid(eng, mid, m, mgen))
                            {
                                uint32_t oc = fr->out_cnt;
                                if (oc + bcount <= obj_cap)
                                {
                                    for (uint32_t k = 0u; k < bcount; k += 1u)
                                    {
                                        const uint32_t ti = bstart + k;
                                        obj_dst[oc++] = (WfPpTok){
                                            .kind = eng->pp_tok_kind[ti],
                                            .len = eng->pp_tok_len[ti],
                                            .flags = (uint8_t)(k == 0u ? (tok.flags & BUSTER_WF_PP_SPACE) : (eng->pp_tok_flags[ti] & BUSTER_WF_PP_SPACE)),
                                            .hs_len = 0u,
                                            .data = eng->pp_tok_data[ti],
                                            .src_off = tok.src_off,
                                            .hs_off = 0u,
                                        };
                                    }
                                    fr->out_cnt = oc;
                                    if (fr->is_prescan && scr_used < fr->out_base + oc) scr_used = fr->out_base + oc;
                                    continue;
                                }
                            }
                        }
                        uint32_t nhs_off = 0u;
                        uint8_t nhs_len = 0u;
                        wf_pp_hs_union_add_fast(eng, tok.hs_off, tok.hs_len, id, &nhs_off, &nhs_len);
                        for (uint32_t k = 0u; k < bcount; k += 1u)
                        {
                            const uint32_t ti = bstart + bcount - 1u - k;
                            uint8_t tk = eng->pp_tok_kind[ti];
                            const uint32_t td = eng->pp_tok_data[ti];
                            if ((tk == WF_TOK_IDENT || (tk >= WF_TOK_KW_FIRST && tk <= WF_TOK_KW_LAST)) &&
                                td < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[td >> 6] >> (td & 63u)) & 1u) != 0u))
                            {
                                tk = WF_TOK_MACRO_IDENT;
                            }
                            WfPpTok bt = {
                                .kind = tk,
                                .len = eng->pp_tok_len[ti],
                                .flags = (uint8_t)((k == bcount - 1u) ? (tok.flags & BUSTER_WF_PP_SPACE) : (eng->pp_tok_flags[ti] & BUSTER_WF_PP_SPACE)),
                                .hs_len = nhs_len,
                                .data = td,
                                .src_off = tok.src_off,
                                .hs_off = nhs_off,
                            };
                            if (fr->in_sp < stk_cap) stk[fr->in_sp++] = bt;
                        }
                    }
                    else
                    {
                        uint32_t nhs_off = 0u;
                        uint8_t nhs_len = 0u;
                        wf_pp_hs_union_add_fast(eng, tok.hs_off, tok.hs_len, id, &nhs_off, &nhs_len);
                        // Object-like macro containing ##: reuse the body substitution + paste phase!
                        if (fr->is_prescan && scr_used < fr->out_base + fr->out_cnt) scr_used = fr->out_base + fr->out_cnt;
                        fr->arg_tok_base = scr_used;
                        fr->subst_base = scr_used;
                        fr->arg_count = 0u;
                        fr->macro_id = id;
                        fr->hs_off = nhs_off;
                        fr->hs_len = nhs_len;
                        fr->inv_flags = tok.flags;
                        fr->inv_src_off = tok.src_off;
                        fr->cur_body_i = 0u;
                    }
                    continue;
                }

                if (m->mac_kind == WF_MAC_FUNC)
                {
                    // If this function-like macro is at the very end of a non-EOF tile, defer so next tile can supply `(`!
                    if (fr->in_sp <= fr->in_base)
                    {
                        if (fp == 0u && allow_defer)
                        {
                            if (fr->in_sp < stk_cap) stk[fr->in_sp++] = tok;
                            if (out_deferred_stk_cnt != NULL) *out_deferred_stk_cnt = fr->in_sp;
                            break;
                        }
                        if (fr->is_prescan)
                        {
                            if (fr->out_base + fr->out_cnt < scr_cap)
                            {
                                scratch[fr->out_base + fr->out_cnt++] = tok;
                                scr_used = fr->out_base + fr->out_cnt;
                            }
                        }
                        else
                        {
                            tok.kind = wf_pp_base_kind_for_id(id);
                            if (fr->out_cnt < out_cap) out_toks[fr->out_cnt++] = tok;
                        }
                        continue;
                    }
                    if (stk[fr->in_sp - 1u].kind != WF_TOK_LPAREN)
                    {
                        // Function-like macro NOT followed by `(`: keep WF_TOK_MACRO_IDENT during prescan so rescan next to `(` expands!
                        if (fr->is_prescan)
                        {
                            if (fr->out_base + fr->out_cnt < scr_cap)
                            {
                                scratch[fr->out_base + fr->out_cnt++] = tok;
                                scr_used = fr->out_base + fr->out_cnt;
                            }
                        }
                        else
                        {
                            tok.kind = wf_pp_base_kind_for_id(id);
                            if (fr->out_cnt < out_cap) out_toks[fr->out_cnt++] = tok;
                        }
                        continue;
                    }

                    // Collect balanced arguments up to matching `)`:
                    if (fr->is_prescan && scr_used < fr->out_base + fr->out_cnt) scr_used = fr->out_base + fr->out_cnt;
                    const uint32_t saved_sp = fr->in_sp;
                    const uint32_t saved_scr = scr_used;
                    fr->in_sp -= 1u; // consume '('
                    const bool is_var = (m->flags & BUSTER_WF_MAC_VARIADIC) != 0u;
                    const uint32_t nparams = m->param_count;
                    const uint32_t fixed_params = (is_var && nparams > 0u) ? (nparams - 1u) : nparams;
                    uint32_t arg_idx = 0u;
                    uint32_t depth = 1u;
                    bool closed = false;
                    WfPpTok rparen_tok;
                    memset(&rparen_tok, 0, sizeof(rparen_tok));

                    fr->arg_tok_base = saved_scr;
                    fr->arg_start[0] = scr_used;
                    fr->arg_len[0] = 0u;
                    bool saw_any_arg_tok = false;

                    uint32_t sp_a = fr->in_sp;
                    const uint32_t ib_a = fr->in_base;
                    while (sp_a > ib_a)
                    {
                        sp_a -= 1u;
                        const WfPpTok* const ap = stk + sp_a;
                        const uint8_t ak = ap->kind;
                        if (__builtin_expect(ak != WF_TOK_LPAREN && ak != WF_TOK_RPAREN && ak != WF_TOK_COMMA, 1))
                        {
                            saw_any_arg_tok = true;
                            if (__builtin_expect(scr_used < scr_cap, 1))
                            {
                                _mm_storeu_si128((__m128i*)(scratch + scr_used), _mm_loadu_si128((const __m128i*)ap));
                                scr_used += 1u;
                            }
                            continue;
                        }
                        if (ak == WF_TOK_LPAREN)
                        {
                            depth += 1u;
                            saw_any_arg_tok = true;
                            if (scr_used < scr_cap)
                            {
                                _mm_storeu_si128((__m128i*)(scratch + scr_used), _mm_loadu_si128((const __m128i*)ap));
                                scr_used += 1u;
                            }
                        }
                        else if (ak == WF_TOK_RPAREN)
                        {
                            depth -= 1u;
                            if (depth == 0u)
                            {
                                rparen_tok = *ap;
                                closed = true;
                                break;
                            }
                            saw_any_arg_tok = true;
                            if (scr_used < scr_cap)
                            {
                                _mm_storeu_si128((__m128i*)(scratch + scr_used), _mm_loadu_si128((const __m128i*)ap));
                                scr_used += 1u;
                            }
                        }
                        else if (depth == 1u && (!is_var || arg_idx < fixed_params))
                        {
                            fr->arg_len[arg_idx] = scr_used - fr->arg_start[arg_idx];
                            arg_idx += 1u;
                            if (arg_idx < 64u)
                            {
                                fr->arg_start[arg_idx] = scr_used;
                                fr->arg_len[arg_idx] = 0u;
                            }
                            saw_any_arg_tok = true;
                        }
                        else
                        {
                            saw_any_arg_tok = true;
                            if (scr_used < scr_cap)
                            {
                                _mm_storeu_si128((__m128i*)(scratch + scr_used), _mm_loadu_si128((const __m128i*)ap));
                                scr_used += 1u;
                            }
                        }
                    }
                    fr->in_sp = sp_a;

                    if (!closed)
                    {
                        // Unclosed macro invocation at non-EOF tile boundary -> defer!
                        scr_used = saved_scr;
                        fr->in_sp = saved_sp;
                        if (fp == 0u && allow_defer)
                        {
                            if (fr->in_sp < stk_cap) stk[fr->in_sp++] = tok;
                            if (out_deferred_stk_cnt != NULL) *out_deferred_stk_cnt = fr->in_sp;
                            break;
                        }
                        // At EOF: emit macro name literally and restore stack.
                        if (fr->is_prescan)
                        {
                            if (fr->out_base + fr->out_cnt < scr_cap)
                            {
                                scratch[fr->out_base + fr->out_cnt++] = tok;
                                scr_used = fr->out_base + fr->out_cnt;
                            }
                        }
                        else
                        {
                            tok.kind = wf_pp_base_kind_for_id(id);
                            if (fr->out_cnt < out_cap) out_toks[fr->out_cnt++] = tok;
                        }
                        continue;
                    }

                    if (m->tok_count == 0u)
                    {
                        scr_used = saved_scr;
                        continue;
                    }

                    if (arg_idx < 64u) fr->arg_len[arg_idx] = scr_used - fr->arg_start[arg_idx];
                    const uint32_t raw_args = (saw_any_arg_tok || arg_idx > 0u) ? (arg_idx + 1u) : 0u;
                    uint32_t total_args = raw_args;
                    // Pad missing trailing variadic/empty args cleanly with empty ranges.
                    while (total_args < nparams && total_args < 64u)
                    {
                        fr->arg_start[total_args] = scr_used;
                        fr->arg_len[total_args] = 0u;
                        total_args += 1u;
                    }

                    // Fast compiled flat plan execution inside Prosser stream (works at all depths fp >= 0, trigger=2 calls, supports __LINE__/__FILE__ & unused-variadic paste!):
                    if (eng->pp_dep_capture_on == 0u &&
                        nparams <= 12u && m->tok_count <= 256u &&
                        !wf_pp_mac_has_va_paste(eng, m))
                    {
                        const uint32_t mgen = eng->pp_macro_gen;
                        bool plan_ok = wf_pp_plan_valid(eng, mid, m, mgen);
                        if (!plan_ok)
                        {
                            if (m->cached_mode != 0u || m->cached_pad >= 11u)
                            {
                                wf_pp_classify_func_d2_cold(eng, m, mgen, true);
                                plan_ok = true;
                            }
                            else
                            {
                                m->cached_pad += 1u;
                            }
                        }
                        else if (m->cached_mode == 10u)
                        {
                            if (m->cached_pad >= 11u)
                            {
                                wf_pp_classify_func_d2_cold(eng, m, mgen, true);
                            }
                            else
                            {
                                m->cached_pad += 1u;
                            }
                        }
                        const uint8_t cm = plan_ok ? m->cached_mode : 0u;
                        if (plan_ok && (cm == 1u || cm == 4u || cm == 7u || cm == 8u || cm == 9u) &&
                            wf_pp_plan_hs_disjoint(eng, mid, tok.hs_off, tok.hs_len))
                        {
                            bool arity_ok = false;
                            if (is_var)
                            {
                                arity_ok = (nparams == 1u || raw_args == nparams || raw_args == fixed_params);
                            }
                            else
                            {
                                arity_ok = (nparams == 0u) ? (!saw_any_arg_tok && arg_idx == 0u) : ((arg_idx + 1u) == nparams);
                            }
                            if (arity_ok)
                            {
                                bool args_clean = true;
                                for (uint32_t pi = 0u; pi < nparams && args_clean; pi += 1u)
                                {
                                    const uint32_t as = fr->arg_start[pi];
                                    const uint32_t al = fr->arg_len[pi];
                                    for (uint32_t ai = 0u; ai < al; ai += 1u)
                                    {
                                        const uint8_t ak = scratch[as + ai].kind;
                                        if (ak == WF_TOK_MACRO_IDENT || (cm == 9u && ak == WF_TOK_PP_NUMBER))
                                        {
                                            args_clean = false;
                                            break;
                                        }
                                    }
                                }
                                if (args_clean)
                                {
                                    const bool next_is_lp = (fr->in_sp > fr->in_base && stk[fr->in_sp - 1u].kind == WF_TOK_LPAREN);
                                    if (cm == 4u)
                                    {
                                        wf_pp_replay_flat_deps(eng, mid);
                                        scr_used = saved_scr;
                                        continue;
                                    }
                                    WfPpTok* const plan_dst = fr->is_prescan ? (scratch + scr_used) : out_toks;
                                    const uint32_t plan_cap = fr->is_prescan ? (scr_cap - scr_used) : out_cap;
                                    uint32_t plan_oc = fr->is_prescan ? 0u : fr->out_cnt;
                                    const uint32_t plan_oc0 = plan_oc;
                                    bool plan_done = false;
                                    if (cm == 9u)
                                    {
                                        plan_done = wf_pp_exec_paste_template_stream_cold(
                                            eng, m, mid, scratch, fr->arg_start, fr->arg_len,
                                            tok.flags, tok.src_off, next_is_lp, plan_dst, &plan_oc, plan_cap);
                                    }
                                    else
                                    {
                                        const uint32_t tbs = (cm >= 7u) ? m->param_start : m->tok_start;
                                        const uint32_t tbn = (cm >= 7u) ? ((uint32_t)m->cached_need + (uint32_t)m->cached_pad) : m->tok_count;
                                        const uint8_t* const bks = eng->pp_tok_kind + tbs;
                                        const uint8_t* const bls = eng->pp_tok_len + tbs;
                                        const uint8_t* const bfls = eng->pp_tok_flags + tbs;
                                        const uint32_t* const bds = eng->pp_tok_data + tbs;
                                        bool emit_ok = true;
                                        for (uint32_t bi = 0u; bi < tbn; bi += 1u)
                                        {
                                            const uint8_t bk = bks[bi];
                                            if (bk == WF_TOK_PP_PARAM)
                                            {
                                                const uint32_t pi = bds[bi];
                                                const uint32_t as = fr->arg_start[pi];
                                                const uint32_t al = fr->arg_len[pi];
                                                if ((bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
                                                {
                                                    if (plan_oc >= plan_cap) { emit_ok = false; break; }
                                                    plan_dst[plan_oc++] = wf_pp_stringify_cold(eng, scratch + as, al, tok.src_off, bfls[bi] & BUSTER_WF_PP_SPACE);
                                                }
                                                else if (al > 0u)
                                                {
                                                    if (plan_oc + al > plan_cap) { emit_ok = false; break; }
                                                    memcpy(plan_dst + plan_oc, scratch + as, (size_t)al * sizeof(WfPpTok));
                                                    plan_dst[plan_oc].flags = (uint8_t)((plan_dst[plan_oc].flags & ~BUSTER_WF_PP_SPACE) | (bfls[bi] & BUSTER_WF_PP_SPACE));
                                                    plan_oc += al;
                                                }
                                            }
                                            else if (__builtin_expect(bk == WF_TOK_MACRO_IDENT, 0))
                                            {
                                                const uint32_t dmid = bds[bi] < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[bds[bi]] : 0u;
                                                const WfMacro* const dm = dmid != 0u ? wf_pp_get_macro(eng, dmid) : NULL;
                                                if (dm == NULL || dm->mac_kind != WF_MAC_DYNAMIC ||
                                                    !(dm->dyn_kind == 1u || dm->dyn_kind == 2u || dm->dyn_kind == 6u) ||
                                                    plan_oc >= plan_cap)
                                                {
                                                    emit_ok = false;
                                                    break;
                                                }
                                                WfPpTok dinv = { .flags = (uint8_t)(bfls[bi] & BUSTER_WF_PP_SPACE), .src_off = tok.src_off };
                                                plan_dst[plan_oc++] = wf_pp_eval_dynamic_cold(eng, dm, &dinv);
                                            }
                                            else
                                            {
                                                if (plan_oc >= plan_cap) { emit_ok = false; break; }
                                                plan_dst[plan_oc++] = (WfPpTok){
                                                    .kind = bk,
                                                    .len = bls[bi],
                                                    .flags = (uint8_t)(bfls[bi] & BUSTER_WF_PP_SPACE),
                                                    .hs_len = 0u,
                                                    .data = bds[bi],
                                                    .src_off = tok.src_off,
                                                    .hs_off = 0u,
                                                };
                                            }
                                        }
                                        if (emit_ok && next_is_lp && plan_oc > plan_oc0)
                                        {
                                            const uint8_t lk = plan_dst[plan_oc - 1u].kind;
                                            const uint32_t ld = plan_dst[plan_oc - 1u].data;
                                            if ((lk == WF_TOK_IDENT || (lk >= WF_TOK_KW_FIRST && lk <= WF_TOK_KW_LAST)) &&
                                                ld < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[ld >> 6] >> (ld & 63u)) & 1u) != 0u))
                                            {
                                                emit_ok = false;
                                            }
                                        }
                                        if (emit_ok)
                                        {
                                            if (plan_oc > plan_oc0)
                                            {
                                                plan_dst[plan_oc0].flags = (uint8_t)((plan_dst[plan_oc0].flags & ~BUSTER_WF_PP_SPACE) | (tok.flags & BUSTER_WF_PP_SPACE));
                                            }
                                            if (cm >= 7u) wf_pp_replay_flat_deps(eng, mid);
                                            plan_done = true;
                                        }
                                    }
                                    if (plan_done)
                                    {
                                        if (fr->is_prescan)
                                        {
                                            const uint32_t nem = plan_oc - plan_oc0;
                                            if (nem > 0u)
                                            {
                                                memmove(scratch + fr->out_base + fr->out_cnt, plan_dst, (size_t)nem * sizeof(WfPpTok));
                                            }
                                            fr->out_cnt += nem;
                                            scr_used = fr->out_base + fr->out_cnt;
                                        }
                                        else
                                        {
                                            fr->out_cnt = plan_oc;
                                            scr_used = saved_scr;
                                        }
                                        continue;
                                    }
                                }
                            }
                        }
                    }

                    uint32_t nhs_off = 0u;
                    uint8_t nhs_len = 0u;
                    wf_pp_hs_intersect_add_fast(eng, tok.hs_off, tok.hs_len, rparen_tok.hs_off, rparen_tok.hs_len, id, &nhs_off, &nhs_len);

                    fr->arg_count = (uint16_t)total_args;
                    fr->subst_base = scr_used;
                    fr->macro_id = id;
                    fr->hs_off = nhs_off;
                    fr->hs_len = nhs_len;
                    fr->inv_flags = tok.flags;
                    fr->inv_src_off = tok.src_off;
                    fr->cur_body_i = 0u;
                    continue;
                }
            }

            if (fr->is_prescan)
            {
                if (fr->out_base + fr->out_cnt < scr_cap)
                {
                    scratch[fr->out_base + fr->out_cnt++] = tok;
                    scr_used = fr->out_base + fr->out_cnt;
                }
            }
            else
            {
                if (fr->out_cnt < out_cap) out_toks[fr->out_cnt++] = tok;
            }
        }
        result = frames[0].out_cnt;
    }
    return result;
}

// ---------------------------------------------------------------------------
// 6. Full #define / #undef / #pragma / #line Handlers
// ---------------------------------------------------------------------------

BUSTER_WF_WARM_FE
static void wf_pp_parse_macro_body_cold(WfEngine* eng, uint32_t mid, bool allow_work_in)
{
    bool done = false;
    WfMacro* const slot = &eng->macros[mid];
    const uint32_t id = slot->ident_id;
    const uint64_t after_name = (uint64_t)slot->tok_start;
    const uint64_t raw_len = (uint64_t)slot->tok_count;
    const uint64_t line_end = after_name + raw_len;
    const uint8_t* const src = eng->src;

    // Zero-copy fast path when no backslash exists on the directive line!
    uint8_t stack_buf[512 + 64];
    const uint8_t* work = src + after_name;
    uint32_t wlen = (uint32_t)raw_len;
    if (raw_len > 0u && wf_pp_has_backslash_avx512(work, (uint32_t)raw_len))
    {
        uint8_t* dst = stack_buf;
        uint32_t work_cap = 512u;
        if (raw_len + 16u > work_cap)
        {
            const uint32_t aoff = wf_src_arena_alloc_cold(eng, (uint32_t)raw_len + 80u);
            if (eng->failed)
            {
                done = true;
            }
            else
            {
                dst = eng->src_arena + aoff;
                work_cap = (uint32_t)raw_len + 16u;
            }
        }
        if (!done)
        {
            wlen = wf_pp_copy_spliced_cold(src, after_name, line_end, dst, work_cap);
            work = dst;
        }
    }
    if (!done)
    {
        bool is_func = false;
        bool is_variadic = false;
        bool gnu_va = false;
        uint32_t param_ids[64];
        uint32_t param_count = 0u;
        uint32_t body_p = 0u;

        // Function-like macro iff '(' immediately follows macro name with ZERO whitespace!
        if (wlen > 0u && work[0] == '(')
        {
            is_func = true;
            uint32_t p = 1u;
            while (p < wlen)
            {
                while (p < wlen && (work[p] == ' ' || work[p] == '\t' || work[p] == '\r' || work[p] == '\n')) p += 1u;
                if (p < wlen && work[p] == '/' && p + 1u < wlen && work[p + 1u] == '*')
                {
                    p += 2u;
                    while (p + 1u < wlen && !(work[p] == '*' && work[p + 1u] == '/')) p += 1u;
                    p = (p + 1u < wlen) ? (p + 2u) : wlen;
                    continue;
                }
                if (p >= wlen) break;
                if (work[p] == ')') { p += 1u; break; }
                if (work[p] == '.' && p + 2u < wlen && work[p + 1u] == '.' && work[p + 2u] == '.')
                {
                    is_variadic = true;
                    if (param_count < 64u) param_ids[param_count++] = eng->va_args_ident_id;
                    p += 3u;
                    while (p < wlen && work[p] != ')') p += 1u;
                    if (p < wlen) p += 1u;
                    break;
                }
                if (wf_pp_is_ident_start(work[p]))
                {
                    const uint32_t ps = p;
                    p += 1u;
                    while (p < wlen && wf_pp_is_ident_cont(work[p])) p += 1u;
                    const uint32_t pid = wf_pp_intern_raw(eng, work + ps, p - ps);
                    while (p < wlen && (work[p] == ' ' || work[p] == '\t')) p += 1u;
                    if (p + 2u < wlen && work[p] == '.' && work[p + 1u] == '.' && work[p + 2u] == '.')
                    {
                        // GNU named variadic parameter `args...`!
                        is_variadic = true;
                        gnu_va = true;
                        if (param_count < 64u) param_ids[param_count++] = pid;
                        p += 3u;
                        while (p < wlen && work[p] != ')') p += 1u;
                        if (p < wlen) p += 1u;
                        break;
                    }
                    if (param_count < 64u) param_ids[param_count++] = pid;
                    while (p < wlen && (work[p] == ' ' || work[p] == '\t')) p += 1u;
                    if (p < wlen && work[p] == ',') p += 1u;
                    continue;
                }
                p += 1u;
            }
            body_p = p;
        }

        // Lex replacement list into temporary WfPpTok array (no macro expansion at #define time!).
        // When called lazily during macro expansion (`!allow_work_in`), never clobber `eng->pp_work_in`!
        WfPpTok body_stack[256];
        static WfPpTok wf_pp_lazy_body_big[2048];
        const uint32_t body_bytes = wlen - body_p;
        WfPpTok* body_toks = body_stack;
        uint32_t body_cap = 256u;
        if (body_bytes > 256u)
        {
            if (allow_work_in && eng->pp_work_in != NULL)
            {
                body_toks = eng->pp_work_in;
                body_cap = eng->pp_work_cap;
            }
            else
            {
                body_toks = wf_pp_lazy_body_big;
                body_cap = 2048u;
            }
        }
        const uint32_t ntok = wf_pp_lex_buffer_cold(eng, work + body_p, body_bytes, (uint32_t)(after_name + body_p), false, body_toks, body_cap);

        WfMacro m;
        memset(&m, 0, sizeof(m));
        m.ident_id = id;
        if (is_variadic) m.flags |= BUSTER_WF_MAC_VARIADIC;
        if (gnu_va) m.flags |= BUSTER_WF_MAC_GNU_VA;

        if (!is_func && ntok == 0u)
        {
            m.mac_kind = WF_MAC_EMPTY;
            m.flags |= BUSTER_WF_MAC_ALWAYS_PLAIN;
            *slot = m;
            wf_pp_sync_mac_fast(eng, mid, slot);
        }
        else
        {
            // Fast single-token object macro (literals, punctuators, keywords, and non-self identifiers -> O(1) in-place replace!).
            if (!is_func && ntok == 1u &&
                body_toks[0].kind != WF_TOK_PP_PASTE && body_toks[0].kind != WF_TOK_PP_STR &&
                body_toks[0].kind != WF_TOK_OTHER && body_toks[0].kind != WF_TOK_PP_EMPTY &&
                body_toks[0].kind != WF_TOK_PP_PLACEMARKER && body_toks[0].kind != WF_TOK_PP_NUMBER)
            {
                uint8_t sk = body_toks[0].kind;
                const uint32_t sd = body_toks[0].data;
                if (sk == WF_TOK_MACRO_IDENT) sk = wf_pp_base_kind_for_id(sd);
                const bool is_id_or_kw = (sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST));
                if (!is_id_or_kw || sd != id)
                {
                    m.mac_kind = WF_MAC_SINGLE;
                    m.single_kind = sk;
                    m.single_data = sd;
                    m.single_len = body_toks[0].len;
                    if (!is_id_or_kw)
                    {
                        m.flags |= BUSTER_WF_MAC_ALWAYS_PLAIN;
                    }
                    if (sk == WF_TOK_INT)
                    {
                        m.flags |= BUSTER_WF_MAC_HAS_INT;
                        m.const_int_val = (int64_t)(int32_t)sd;
                    }
                    else if (sk == WF_TOK_INT64 && sd < eng->i64_count)
                    {
                        m.flags |= BUSTER_WF_MAC_HAS_INT;
                        m.const_int_val = (int64_t)eng->i64_pool[sd];
                    }
                    *slot = m;
                    wf_pp_sync_mac_fast(eng, mid, slot);
                    done = true;
                }
            }
            if (!done)
            {
                // Store params and body tokens into slab pool:
                if (is_func && param_count > 0u)
                {
                    if (__builtin_expect(eng->pp_param_used + param_count > eng->pp_param_cap, 0))
                    {
                        wf_fail_cold(eng, "macro parameter pool exhausted");
                        done = true;
                    }
                    else
                    {
                        m.param_start = eng->pp_param_used;
                        m.param_count = (uint16_t)param_count;
                        memcpy(eng->pp_param_ids + m.param_start, param_ids, (size_t)param_count * sizeof(uint32_t));
                        eng->pp_param_used += param_count;
                    }
                }
                if (!done)
                {
                    if (__builtin_expect(eng->pp_tok_used + ntok > eng->pp_tok_cap, 0))
                    {
                        wf_fail_cold(eng, "macro token pool exhausted");
                    }
                    else
                    {
                        const uint32_t tstart = eng->pp_tok_used;
                        uint32_t tw = tstart;
                        bool body_has_line = false;
                        const bool fast_pmatch = is_func && param_count > 0u && param_count <= 16u;
                        __m512i param_v0 = _mm512_setzero_si512();
                        __mmask16 param_k = 0u;
                        if (fast_pmatch)
                        {
                            if (param_count < 16u) memset(param_ids + param_count, 0, (16u - param_count) * sizeof(uint32_t));
                            param_v0 = _mm512_loadu_si512((const void*)param_ids);
                            param_k = (__mmask16)((1u << param_count) - 1u);
                        }
                        for (uint32_t i = 0u; i < ntok; i += 1u)
                        {
                            uint8_t k = body_toks[i].kind;
                            uint8_t l = body_toks[i].len;
                            uint8_t fl = (uint8_t)(i == 0u ? 0u : (body_toks[i].flags & BUSTER_WF_PP_SPACE));
                            uint32_t d = body_toks[i].data;

                            if (k == WF_TOK_PP_PASTE)
                            {
                                m.flags |= BUSTER_WF_MAC_HAS_PASTE;
                            }

                            // Handle `# param` stringification in function-like macro!
                            if (is_func && k == WF_TOK_PP_STR && i + 1u < ntok)
                            {
                                const uint8_t nk = body_toks[i + 1u].kind;
                                const uint32_t nd = body_toks[i + 1u].data;
                                if (nk == WF_TOK_IDENT || nk == WF_TOK_MACRO_IDENT || (nk >= WF_TOK_KW_FIRST && nk <= WF_TOK_KW_LAST))
                                {
                                    int32_t pmatch = -1;
                                    if (fast_pmatch)
                                    {
                                        const uint32_t pm = (uint32_t)_mm512_mask_cmpeq_epi32_mask(param_k, param_v0, _mm512_set1_epi32((int)nd));
                                        if (pm != 0u) pmatch = (int32_t)__builtin_ctz(pm);
                                    }
                                    else
                                    {
                                        for (uint32_t pi = 0u; pi < param_count; pi += 1u)
                                        {
                                            if (param_ids[pi] == nd) { pmatch = (int32_t)pi; break; }
                                        }
                                    }
                                    if (pmatch >= 0)
                                    {
                                        m.flags |= BUSTER_WF_MAC_USES_PARAMS;
                                        eng->pp_tok_kind[tw] = WF_TOK_PP_PARAM;
                                        eng->pp_tok_len[tw] = 0u;
                                        eng->pp_tok_flags[tw] = (uint8_t)(fl | BUSTER_WF_PP_PARAM_STR);
                                        eng->pp_tok_data[tw] = (uint32_t)pmatch;
                                        tw += 1u;
                                        i += 1u;
                                        continue;
                                    }
                                }
                            }

                            // Convert identifier matching a parameter name into WF_TOK_PP_PARAM!
                            if (is_func && (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST)))
                            {
                                int32_t pmatch = -1;
                                if (fast_pmatch)
                                {
                                    const uint32_t pm = (uint32_t)_mm512_mask_cmpeq_epi32_mask(param_k, param_v0, _mm512_set1_epi32((int)d));
                                    if (pm != 0u) pmatch = (int32_t)__builtin_ctz(pm);
                                }
                                else
                                {
                                    for (uint32_t pi = 0u; pi < param_count; pi += 1u)
                                    {
                                        if (param_ids[pi] == d) { pmatch = (int32_t)pi; break; }
                                    }
                                }
                                if (pmatch >= 0)
                                {
                                    m.flags |= BUSTER_WF_MAC_USES_PARAMS;
                                    const bool adj_paste = (i > 0u && body_toks[i - 1u].kind == WF_TOK_PP_PASTE) ||
                                                           (i + 1u < ntok && body_toks[i + 1u].kind == WF_TOK_PP_PASTE);
                                    eng->pp_tok_kind[tw] = WF_TOK_PP_PARAM;
                                    eng->pp_tok_len[tw] = 0u;
                                    eng->pp_tok_flags[tw] = (uint8_t)(fl | (adj_paste ? BUSTER_WF_PP_PARAM_RAW : 0u));
                                    eng->pp_tok_data[tw] = (uint32_t)pmatch;
                                    tw += 1u;
                                    continue;
                                }
                            }

                            // Store raw non-macro kind for identifiers so redefinition later resolves dynamically!
                            if (k == WF_TOK_MACRO_IDENT) k = wf_pp_base_kind_for_id(d);
                            if ((k == WF_TOK_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST)) && d < BUSTER_WF_MAX_IDENTS)
                            {
                                if (eng->line_ident_id != 0u && d == eng->line_ident_id) body_has_line = true;
                                else if (eng->pp_has_line_macros)
                                {
                                    const uint32_t smid = eng->macro_of_ident[d];
                                    if (smid != 0u && (eng->macros[smid].flags & BUSTER_WF_MAC_HAS_LINE) != 0u) body_has_line = true;
                                }
                            }
                            eng->pp_tok_kind[tw] = k;
                            eng->pp_tok_len[tw] = l;
                            eng->pp_tok_flags[tw] = fl;
                            eng->pp_tok_data[tw] = d;
                            tw += 1u;
                        }

                        if (body_has_line)
                        {
                            m.flags |= BUSTER_WF_MAC_HAS_LINE;
                            eng->pp_has_line_macros = true;
                            wf_pp_evict_ident_caches_cold(eng, m.ident_id);
                        }

                        eng->pp_tok_used = tw;
                        m.mac_kind = is_func ? WF_MAC_FUNC : WF_MAC_OBJECT;
                        m.tok_start = tstart;
                        m.tok_count = tw - tstart;

                        // Cache simple constant int for `(123)` or `-1` so `#if MACRO` fast-path hits on subsequent tests!
                        if (!is_func && m.tok_count == 2u && eng->pp_tok_kind[tstart] == WF_TOK_MINUS && eng->pp_tok_kind[tstart + 1u] == WF_TOK_INT)
                        {
                            m.flags |= BUSTER_WF_MAC_HAS_INT;
                            m.const_int_val = -(int64_t)(uint64_t)eng->pp_tok_data[tstart + 1u];
                        }
                        else if (!is_func && m.tok_count == 3u && eng->pp_tok_kind[tstart] == WF_TOK_LPAREN &&
                                 eng->pp_tok_kind[tstart + 1u] == WF_TOK_INT && eng->pp_tok_kind[tstart + 2u] == WF_TOK_RPAREN)
                        {
                            m.flags |= BUSTER_WF_MAC_HAS_INT;
                            m.const_int_val = (int64_t)(uint64_t)eng->pp_tok_data[tstart + 1u];
                        }

                        *slot = m;
                        wf_pp_sync_mac_fast(eng, mid, slot);
                    }
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_materialize_macro_cold(WfEngine* eng, uint32_t mid)
{
    wf_pp_parse_macro_body_cold(eng, mid, false);
}

BUSTER_WF_WARM_FE
static void wf_pp_define_full_cold(WfEngine* eng, uint64_t name_start, uint32_t name_len, uint64_t after_name, uint64_t line_end)
{
    if (__builtin_expect(eng->pp_baked_lazy, 0)) wf_materialize_baked_pp_cold(eng);
    if (name_len != 0u)
    {
        const uint8_t* const src = eng->src;
        const uint8_t* const np = src + name_start;
        const uint32_t prev_id_cnt = eng->ident_count;
        uint32_t hash = 0u;
        uint32_t id = 0u;
        WfT1Entry* t1e = NULL;
        if (__builtin_expect(name_len <= 8u, 1))
        {
            const uint64_t k8 = wf_load_key8_src(np, name_len);
            hash = wf_t1s_hash8(k8);
            id = (uint32_t)wf_t1s_intern_8_cold(eng, name_len, k8, hash);
        }
        else if (__builtin_expect(name_len <= 24u, 1))
        {
            const __m256i vk = wf_load_key24_src(np, name_len);
            const uint64_t h64 = wf_t1_hash24_ymm(vk);
            hash = wf_h64_to_l2(h64);
            t1e = wf_t1_intern_24_entry_cold(eng, name_len, vk, h64);
            id = t1e != NULL ? t1e->data : 0u;
        }
        else
        {
            hash = wf_hash_long(np, name_len);
            id = (uint32_t)wf_intern_l2(eng, np, name_len, hash, 0u);
        }
        if (id != 0u && id < BUSTER_WF_MAX_IDENTS)
        {
            const bool is_new_ident = (id > prev_id_cnt);

            const uint64_t raw_len = line_end > after_name ? (line_end - after_name) : 0u;
            WfMacro m;
            memset(&m, 0, sizeof(m));
            m.ident_id = id;
            if (raw_len == 0u)
            {
                m.mac_kind = WF_MAC_EMPTY;
                wf_pp_install_macro_hashed(eng, id, &m, is_new_ident, np, name_len, hash, t1e);
                if (__builtin_expect(eng->batch_mode || eng->hdr_cache_enabled, 0))
                {
                    const uint32_t mid = eng->macro_of_ident[id];
                    const uint64_t dh = UINT64_C(0x1111111111111111);
                    if (mid != 0u) eng->macro_def_hash[mid] = dh;
                    if (__builtin_expect(eng->hdr_rec_active, 0))
                    {
                        wf_hdr_rec_mac_eff_cold(eng, id, np, name_len, 1u, 0u, 0u, dh);
                    }
                }
            }
            else
            {
                if (raw_len >= 8u)
                {
                    // Single-load __LINE__ detector: 98% of bodies lack "__" so only 1 ZMM load + 1 vpcmpeqb executes!
                    const __m512i vu = _mm512_set1_epi8('_');
                    const uint8_t* const bp = src + after_name;
                    const uint64_t lim = raw_len - 7u;
                    bool found_line = false;
                    for (uint64_t off = 0u; !found_line && off < lim; off += 57u)
                    {
                        const uint32_t rem = (lim - off) < 57u ? (uint32_t)(lim - off) : 57u;
                        const uint64_t km = (UINT64_C(1) << rem) - 1u;
                        const __m512i v0 = _mm512_loadu_si512((const void*)(bp + off));
                        const uint64_t mu = (uint64_t)_mm512_cmpeq_epi8_mask(v0, vu);
                        uint64_t cand = (mu & (mu >> 1)) & km;
                        if (__builtin_expect(cand != 0u, 0))
                        {
                            const uint64_t mL = (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('L'));
                            cand &= (mL >> 2);
                            while (!found_line && cand != 0u)
                            {
                                const uint32_t b = (uint32_t)__builtin_ctzll(cand);
                                cand &= cand - 1u;
                                if (memcmp(bp + off + b, "__LINE__", 8u) == 0)
                                {
                                    m.flags |= BUSTER_WF_MAC_HAS_LINE;
                                    found_line = true;
                                }
                            }
                        }
                    }
                }
                m.mac_kind = WF_MAC_LAZY;
                m.tok_start = (uint32_t)after_name;
                m.tok_count = (uint32_t)raw_len;
                // Detect constant integer value for #if fast evaluation (e.g. 201710L, 2147483647, (1), (-1)) and eagerly classify plain int / empty bodies!
                if (raw_len >= 1u && raw_len <= 128u && (src[after_name] == ' ' || src[after_name] == '\t'))
                {
                    uint64_t p = after_name + 1u;
                    uint64_t e = line_end;
                    if (e > p && src[e - 1u] == '\n') e -= 1u;
                    while (p < e && (src[p] == ' ' || src[p] == '\t')) p += 1u;
                    if (p == e || wf_pp_tail_is_ws_or_comment(src, p, e))
                    {
                        m.mac_kind = WF_MAC_EMPTY;
                        m.tok_start = 0u;
                        m.tok_count = 0u;
                        m.flags |= BUSTER_WF_MAC_ALWAYS_PLAIN;
                    }
                    else
                    {
                        bool par = false;
                        if (p < e && src[p] == '(')
                        {
                            par = true;
                            p += 1u;
                            while (p < e && (src[p] == ' ' || src[p] == '\t')) p += 1u;
                        }
                        bool neg = false;
                        if (p < e && src[p] == '-')
                        {
                            neg = true;
                            p += 1u;
                            while (p < e && (src[p] == ' ' || src[p] == '\t')) p += 1u;
                        }
                        if (p < e && (uint8_t)(src[p] - '0') <= 9u)
                        {
                            const uint64_t ds = p;
                            while (p < e && wf_ident_char_lut[src[p]] != 0u) p += 1u;
                            const uint32_t orig_dlen = (uint32_t)(p - ds);
                            uint32_t dlen = orig_dlen;
                            bool has_u = false;
                            while (dlen > 1u)
                            {
                                const uint8_t lc = src[ds + dlen - 1u];
                                if (lc == 'L' || lc == 'l') { dlen -= 1u; continue; }
                                if (lc == 'U' || lc == 'u') { has_u = true; break; }
                                break;
                            }
                            if (!has_u && dlen >= 1u && dlen <= 10u)
                            {
                                uint64_t q2 = p;
                                bool ok = true;
                                if (par)
                                {
                                    while (q2 < e && (src[q2] == ' ' || src[q2] == '\t')) q2 += 1u;
                                    if (q2 >= e || src[q2] != ')') ok = false;
                                    else q2 += 1u;
                                }
                                if (ok && wf_pp_tail_is_ws_or_comment(src, q2, e))
                                {
                                    uint64_t val = 0u;
                                    uint32_t u32 = 0u;
                                    if (dlen == 1u) val = (uint64_t)(src[ds] - '0');
                                    else if (dlen == 2u && src[ds] != '0' && (uint8_t)(src[ds + 1u] - '0') <= 9u) val = (uint64_t)(src[ds] - '0') * 10u + (uint64_t)(src[ds + 1u] - '0');
                                    else if (dlen >= 3u && wf_parse_int_3p_fast(src + ds, dlen, &u32)) val = (uint64_t)u32;
                                    else if (dlen >= 9u && dlen <= 10u && src[ds] != '0')
                                    {
                                        for (uint32_t k = 0u; k < dlen; k += 1u)
                                        {
                                            const uint32_t d = (uint32_t)(src[ds + k] - '0');
                                            if (d > 9u) { ok = false; break; }
                                            val = val * 10u + (uint64_t)d;
                                        }
                                    }
                                    else ok = false;
                                    if (ok && val <= UINT64_C(0x7fffffff))
                                    {
                                        m.flags |= BUSTER_WF_MAC_HAS_INT;
                                        m.const_int_val = neg ? -(int64_t)val : (int64_t)val;
                                        if (!par && !neg && orig_dlen == dlen &&
                                            (dlen == 1u || src[ds] != '0' || src[ds + 1u] == 'x' || src[ds + 1u] == 'X'))
                                        {
                                            m.mac_kind = WF_MAC_SINGLE;
                                            m.single_kind = WF_TOK_INT;
                                            m.single_len = (uint8_t)dlen;
                                            m.single_data = (uint32_t)val;
                                            m.tok_start = 0u;
                                            m.tok_count = 0u;
                                            m.flags |= BUSTER_WF_MAC_ALWAYS_PLAIN;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                wf_pp_install_macro_hashed(eng, id, &m, is_new_ident, np, name_len, hash, t1e);
                const uint32_t mid = eng->macro_of_ident[id];
                if (__builtin_expect(eng->batch_mode || eng->hdr_cache_enabled, 0))
                {
                    const uint64_t dh = wf_hash_bytes64(src + after_name, (uint32_t)raw_len);
                    if (mid != 0u) eng->macro_def_hash[mid] = dh;
                    if (__builtin_expect(eng->hdr_rec_active, 0))
                    {
                        wf_hdr_rec_mac_eff_cold(eng, id, np, name_len, 3u, (uint32_t)after_name, (uint32_t)raw_len, dh);
                    }
                }
                if (__builtin_expect(raw_len > 2048u, 0))
                {
                    if (mid != 0u) wf_pp_parse_macro_body_cold(eng, mid, true);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 7. System Include Paths, Header Resolution, MI Guard Detection, #include
// ---------------------------------------------------------------------------

struct wf_linux_dirent64
{
    uint64_t d_ino;
    int64_t d_off;
    uint16_t d_reclen;
    uint8_t d_type;
    char d_name[];
};

static inline uint32_t wf_pp_hash_name(const char* s, uint32_t len)
{
    uint32_t result;
    if (__builtin_expect(len <= 64u, 1))
    {
        const __mmask64 km = len == 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << len) - 1u));
        result = wf_t1l_hash_zmm(_mm512_maskz_loadu_epi8(km, (const uint8_t*)s));
    }
    else
    {
        if (__builtin_expect(len <= 128u, 1))
        {
            const __m512i k1 = _mm512_set_epi64(
                (long long)UINT64_C(0x6c62272e07bb0142), (long long)UINT64_C(0x62b821756295c58d),
                (long long)UINT64_C(0x517cc1b727220a95), (long long)UINT64_C(0x9e3779b97f4a7c15),
                (long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0xbf58476d1ce4e5b9),
                (long long)UINT64_C(0x2545f4914f6cdd1d), (long long)UINT64_C(0x9e3779b185ebca87));
            const __m512i k2 = _mm512_set_epi64(
                (long long)UINT64_C(0x94d049bb133111eb), (long long)UINT64_C(0xbf58476d1ce4e5b9),
                (long long)UINT64_C(0x2545f4914f6cdd1d), (long long)UINT64_C(0x9e3779b185ebca87),
                (long long)UINT64_C(0x6c62272e07bb0142), (long long)UINT64_C(0x62b821756295c58d),
                (long long)UINT64_C(0x517cc1b727220a95), (long long)UINT64_C(0x9e3779b97f4a7c15));
            const __m512i v0 = _mm512_loadu_si512((const void*)s);
            const uint32_t rem = len - 64u;
            const __mmask64 km = rem == 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << rem) - 1u));
            const __m512i v1 = _mm512_maskz_loadu_epi8(km, (const uint8_t*)s + 64u);
            const __m512i r = _mm512_xor_si512(_mm512_aesenc_epi128(_mm512_xor_si512(v0, k1), k1),
                                               _mm512_aesenc_epi128(_mm512_xor_si512(v1, k2), k2));
            const __m256i m2 = _mm256_xor_si256(_mm512_castsi512_si256(r), _mm512_extracti64x4_epi64(r, 1));
            const __m128i m1 = _mm_xor_si128(_mm256_castsi256_si128(m2), _mm256_extracti128_si256(m2, 1));
            const __m128i h2 = _mm_aesenc_si128(m1, _mm512_castsi512_si128(k1));
            result = wf_h64_to_l2((uint64_t)_mm_cvtsi128_si64(h2));
        }
        else
        {
            result = wf_hash_gt64_cold((const uint8_t*)s, len);
        }
    }
    return result;
}

static inline void wf_pp_dir_bloom_add(uint64_t bloom[16], const char* s, uint32_t len)
{
    const uint32_t h = wf_pp_hash_name(s, len);
    const uint32_t h2 = h * UINT32_C(0x9e3779b1);
    const uint32_t b0 = h & 1023u;
    const uint32_t b1 = (h >> 10) & 1023u;
    const uint32_t b2 = (h2 >> 22) & 1023u;
    bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
    bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
    bloom[b2 >> 6] |= UINT64_C(1) << (b2 & 63u);
}

static inline bool wf_pp_dir_bloom_has(const uint64_t bloom[16], const char* s, uint32_t len)
{
    bool result;
    if (len == 0u || s[0] == '.')
    {
        result = true;
    }
    else
    {
        const uint32_t h = wf_pp_hash_name(s, len);
        const uint32_t h2 = h * UINT32_C(0x9e3779b1);
        const uint32_t b0 = h & 1023u;
        const uint32_t b1 = (h >> 10) & 1023u;
        const uint32_t b2 = (h2 >> 22) & 1023u;
        result = (((bloom[b0 >> 6] >> (b0 & 63u)) & 1u) != 0u) &&
                 (((bloom[b1 >> 6] >> (b1 & 63u)) & 1u) != 0u) &&
                 (((bloom[b2 >> 6] >> (b2 & 63u)) & 1u) != 0u);
    }
    return result;
}

BUSTER_WF_WARM_FE
static void wf_pp_init_sys_dirs_cold(WfEngine* eng)
{
    if (!eng->pp_sys_dirs_inited)
    {
        eng->pp_sys_dirs_inited = true;
        eng->inc_sys_start = eng->inc_dir_count;

        if (!eng->pp_nostdinc)
        {
            uint32_t sbuf_i = 0u;
            bool found_clang_inc = false;
#ifdef __clang_major__
            snprintf(eng->sys_inc_buf[sbuf_i], sizeof(eng->sys_inc_buf[0]), "/usr/lib/clang/%d/include", (int)__clang_major__);
            if (access(eng->sys_inc_buf[sbuf_i], R_OK | X_OK) == 0)
            {
                if (eng->inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng->inc_dirs[eng->inc_dir_count++] = eng->sys_inc_buf[sbuf_i++];
                found_clang_inc = true;
            }
#endif
            if (!found_clang_inc)
            {
                // Probe Clang builtin include dir (highest installed version first) for stddef/stdarg/stdint/limits/float/stdbool.
                for (int ver = 25; ver >= 14; ver -= 1)
                {
                    snprintf(eng->sys_inc_buf[sbuf_i], sizeof(eng->sys_inc_buf[0]), "/usr/lib/clang/%d/include", ver);
                    if (access(eng->sys_inc_buf[sbuf_i], R_OK | X_OK) == 0)
                    {
                        if (eng->inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng->inc_dirs[eng->inc_dir_count++] = eng->sys_inc_buf[sbuf_i++];
                        break;
                    }
                }
            }
            static const char* const std_dirs[] = {
                "/usr/local/include",
                "/usr/include/x86_64-linux-gnu",
                "/usr/include",
            };
            for (uint32_t i = 0u; i < (uint32_t)(sizeof(std_dirs) / sizeof(std_dirs[0])); i += 1u)
            {
                if (eng->inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                {
                    eng->inc_dirs[eng->inc_dir_count++] = std_dirs[i];
                }
            }
        }

        // Lazily open dir FDs when reached and defer getdents64 bloom build until a directory misses repeatedly!
        for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
        {
            eng->inc_dir_fds[d] = -2;
            eng->inc_dir_misses[d] = 0u;
            eng->inc_dir_has_bloom[d] = false;
            eng->inc_dir_empty[d] = false;
        }
    }
}

BUSTER_WF_COLD
static int wf_pp_ensure_dir_fd_cold(WfEngine* eng, uint32_t d)
{
    int dfd = eng->inc_dir_fds[d];
    if (dfd == -2)
    {
        dfd = open(eng->inc_dirs[d], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        eng->inc_dir_fds[d] = dfd;
        if (dfd < 0)
        {
            eng->inc_dir_empty[d] = true;
        }
    }
    return dfd;
}

BUSTER_WF_COLD
static void wf_pp_build_dir_bloom_cold(WfEngine* eng, uint32_t d)
{
    const int dfd = eng->inc_dir_fds[d];
    if (!(dfd < 0 || eng->inc_dir_has_bloom[d] || eng->inc_dir_empty[d]))
    {
        memset(eng->inc_dir_bloom[d], 0, sizeof(eng->inc_dir_bloom[d]));
        uint8_t dbuf[32768];
        uint32_t entries = 0u;
        bool reached_eof = false;
        for (uint32_t pass = 0u; pass < 8u; pass += 1u)
        {
            const long nread = syscall(SYS_getdents64, dfd, dbuf, (size_t)sizeof(dbuf));
            if (nread < 0) break;
            if (nread == 0)
            {
                reached_eof = true;
                break;
            }
            long bpos = 0;
            while (bpos < nread)
            {
                const struct wf_linux_dirent64* const de = (const struct wf_linux_dirent64*)(dbuf + bpos);
                const char* const dn = de->d_name;
                if (!(dn[0] == '.' && (dn[1] == '\0' || (dn[1] == '.' && dn[2] == '\0'))))
                {
                    wf_pp_dir_bloom_add(eng->inc_dir_bloom[d], dn, (uint32_t)strlen(dn));
                    entries += 1u;
                }
                if (de->d_reclen == 0u) break;
                bpos += (long)de->d_reclen;
            }
        }
        if (reached_eof)
        {
            if (entries == 0u) eng->inc_dir_empty[d] = true;
            else eng->inc_dir_has_bloom[d] = true;
        }
    }
}

static inline void wf_pp_join_dir_path(const char* dir, const char* name, char* out, uint32_t cap)
{
    const uint32_t dl = (uint32_t)strlen(dir);
    const uint32_t nl = (uint32_t)strlen(name);
    if (dl + 1u + nl + 1u <= cap)
    {
        memcpy(out, dir, dl);
        out[dl] = '/';
        memcpy(out + dl + 1u, name, nl + 1u);
    }
    else
    {
        snprintf(out, cap, "%s/%s", dir, name);
    }
}

BUSTER_WF_WARM_FE
static bool wf_pp_resolve_include_cold(WfEngine* eng, const char* name, bool is_angled, bool is_next,
                                       char* out_path, uint32_t out_cap, uint32_t* out_dir_idx)
{
    bool result;
    bool done = false;
    if (name[0] == '/')
    {
        if (access(name, R_OK) == 0)
        {
            snprintf(out_path, out_cap, "%s", name);
            if (out_dir_idx != NULL) *out_dir_idx = 0u;
            result = true;
        }
        else
        {
            result = false;
        }
    }
    else
    {
        const WfIncFrame* const cur = &eng->inc_stack[eng->inc_depth];
        if (!is_angled && !is_next && cur->file_path_len > 0u)
        {
            // Search relative to current file's directory before initializing system include dirs!
            const char* const cp = (const char*)(eng->src_arena + cur->file_path_off);
            uint32_t slash = cur->file_path_len;
            while (slash > 0u && cp[slash - 1u] != '/') slash -= 1u;
            if (slash > 0u)
            {
                snprintf(out_path, out_cap, "%.*s%s", (int)slash, cp, name);
            }
            else
            {
                snprintf(out_path, out_cap, "%s", name);
            }
            if (access(out_path, R_OK) == 0)
            {
                if (out_dir_idx != NULL) *out_dir_idx = UINT32_MAX;
                result = true;
                done = true;
            }
        }
        if (!done)
        {
            wf_pp_init_sys_dirs_cold(eng);
            uint32_t comp_len = 0u;
            while (name[comp_len] != '\0' && name[comp_len] != '/') comp_len += 1u;
            const uint32_t start_d = is_next ? (cur->dir_idx == UINT32_MAX ? 0u : cur->dir_idx + 1u) : 0u;
            for (uint32_t d = start_d; d < eng->inc_dir_count; d += 1u)
            {
                if (eng->inc_dir_empty[d]) continue;
                if (eng->inc_dir_has_bloom[d] && !wf_pp_dir_bloom_has(eng->inc_dir_bloom[d], name, comp_len)) continue;
                const int dfd = eng->inc_dir_fds[d] == -2 ? wf_pp_ensure_dir_fd_cold(eng, d) : eng->inc_dir_fds[d];
                if (dfd >= 0)
                {
                    if (faccessat(dfd, name, R_OK, 0) == 0)
                    {
                        wf_pp_join_dir_path(eng->inc_dirs[d], name, out_path, out_cap);
                        if (out_dir_idx != NULL) *out_dir_idx = d;
                        result = true;
                        done = true;
                        break;
                    }
                    if (!eng->inc_dir_has_bloom[d])
                    {
                        eng->inc_dir_misses[d] += 1u;
                        const uint32_t thresh = (!eng->batch_mode && !eng->is_unity && eng->src_len < 65536u && d < eng->inc_sys_start) ? 24u : 4u;
                        if (eng->inc_dir_misses[d] == thresh && d + 1u < eng->inc_dir_count) wf_pp_build_dir_bloom_cold(eng, d);
                    }
                }
            }
            if (!done)
            {
                result = false;
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static int wf_pp_open_include_cold(WfEngine* eng, const char* name, bool is_angled, bool is_next,
                                   char* out_path, uint32_t out_cap, uint32_t* out_dir_idx)
{
    int result;
    bool done = false;
    if (name[0] == '/')
    {
        const int fd = open(name, O_RDONLY);
        if (fd >= 0)
        {
            snprintf(out_path, out_cap, "%s", name);
            if (out_dir_idx != NULL) *out_dir_idx = 0u;
            result = fd;
        }
        else
        {
            result = -1;
        }
    }
    else
    {
        const WfIncFrame* const cur = &eng->inc_stack[eng->inc_depth];
        if (!is_angled && !is_next && cur->file_path_len > 0u)
        {
            const char* const cp = (const char*)(eng->src_arena + cur->file_path_off);
            uint32_t slash = cur->file_path_len;
            while (slash > 0u && cp[slash - 1u] != '/') slash -= 1u;
            if (slash > 0u)
            {
                snprintf(out_path, out_cap, "%.*s%s", (int)slash, cp, name);
            }
            else
            {
                snprintf(out_path, out_cap, "%s", name);
            }
            const int fd = open(out_path, O_RDONLY);
            if (fd >= 0)
            {
                if (out_dir_idx != NULL) *out_dir_idx = UINT32_MAX;
                result = fd;
                done = true;
            }
        }
        if (!done)
        {
            wf_pp_init_sys_dirs_cold(eng);
            uint32_t comp_len = 0u;
            while (name[comp_len] != '\0' && name[comp_len] != '/') comp_len += 1u;
            const uint32_t start_d = is_next ? (cur->dir_idx == UINT32_MAX ? 0u : cur->dir_idx + 1u) : 0u;
            for (uint32_t d = start_d; d < eng->inc_dir_count; d += 1u)
            {
                if (eng->inc_dir_empty[d]) continue;
                if (eng->inc_dir_has_bloom[d] && !wf_pp_dir_bloom_has(eng->inc_dir_bloom[d], name, comp_len)) continue;
                const int dfd = eng->inc_dir_fds[d] == -2 ? wf_pp_ensure_dir_fd_cold(eng, d) : eng->inc_dir_fds[d];
                if (dfd >= 0)
                {
                    const int fd = openat(dfd, name, O_RDONLY);
                    if (fd >= 0)
                    {
                        wf_pp_join_dir_path(eng->inc_dirs[d], name, out_path, out_cap);
                        if (out_dir_idx != NULL) *out_dir_idx = d;
                        result = fd;
                        done = true;
                        break;
                    }
                    if (!eng->inc_dir_has_bloom[d])
                    {
                        eng->inc_dir_misses[d] += 1u;
                        const uint32_t thresh = (!eng->batch_mode && !eng->is_unity && eng->src_len < 65536u && d < eng->inc_sys_start) ? 24u : 4u;
                        if (eng->inc_dir_misses[d] == thresh && d + 1u < eng->inc_dir_count) wf_pp_build_dir_bloom_cold(eng, d);
                    }
                }
            }
            if (!done)
            {
                result = -1;
            }
        }
    }
    return result;
}

static inline uint32_t wf_guard_skip_bc(const uint8_t* src, uint32_t p, uint32_t end)
{
    uint32_t result;
    bool done = false;
    const __m512i v_star = _mm512_set1_epi8('*');
    const __m512i v_slash = _mm512_set1_epi8('/');
    while (p + 129u <= end)
    {
        const uint8_t* const b = src + p;
        const __mmask64 s0 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(b), v_star);
        const __mmask64 s1 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(b + 64u), v_star);
        const uint64_t lo = _mm512_mask_cmpeq_epi8_mask(s0, _mm512_loadu_si512(b + 1u), v_slash);
        const uint64_t hi = _mm512_mask_cmpeq_epi8_mask(s1, _mm512_loadu_si512(b + 65u), v_slash);
        if ((lo | hi) != 0u)
        {
            const uint32_t off = lo != 0u ? (uint32_t)_tzcnt_u64(lo) : 64u + (uint32_t)_tzcnt_u64(hi);
            result = p + off + 2u;
            done = true;
            break;
        }
        p += 128u;
    }
    if (!done)
    {
        while (p + 65u <= end)
        {
            const uint8_t* const b = src + p;
            const __mmask64 s0 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(b), v_star);
            const uint64_t lo = _mm512_mask_cmpeq_epi8_mask(s0, _mm512_loadu_si512(b + 1u), v_slash);
            if (lo != 0u)
            {
                result = p + (uint32_t)_tzcnt_u64(lo) + 2u;
                done = true;
                break;
            }
            p += 64u;
        }
        if (!done)
        {
            while (p + 1u < end)
            {
                if (src[p] == '*' && src[p + 1u] == '/')
                {
                    result = p + 2u;
                    done = true;
                    break;
                }
                p += 1u;
            }
            if (!done)
            {
                result = end;
            }
        }
    }
    return result;
}

static inline uint32_t wf_guard_skip_line(const uint8_t* src, uint32_t p, uint32_t end)
{
    uint32_t result;
    bool done = false;
    const __m512i v_nl = _mm512_set1_epi8('\n');
    while (p < end)
    {
        const uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + p)), v_nl);
        if (m != 0u)
        {
            const uint32_t np = p + (uint32_t)__builtin_ctzll(m);
            if (np >= end)
            {
                result = end;
                done = true;
                break;
            }
            if (np > 0u && (src[np - 1u] == '\\' || (np > 1u && src[np - 1u] == '\r' && src[np - 2u] == '\\')))
            {
                p = np + 1u;
                continue;
            }
            result = np + 1u;
            done = true;
            break;
        }
        p += 64u;
    }
    if (!done)
    {
        result = end;
    }
    return result;
}

static inline uint32_t wf_guard_skip_ws_cmt(const uint8_t* src, uint32_t p, uint32_t end)
{
    while (p < end)
    {
        if (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n') { p += 1u; continue; }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '/') { p = wf_guard_skip_line(src, p + 2u, end); continue; }
        if (src[p] == '/' && p + 1u < end && src[p + 1u] == '*') { p = wf_guard_skip_bc(src, p + 2u, end); continue; }
        break;
    }
    return p;
}

// Detect classic MI include guard (`#ifndef GUARD` + `#define GUARD` ... matching `#endif` at EOF).
BUSTER_WF_WARM_FE
static uint32_t wf_pp_detect_guard_cold(const WfEngine* eng, uint32_t start, uint32_t end, uint32_t* out_off)
{
    uint32_t result;
    bool done = false;
    const uint8_t* const src = eng->src;
    uint32_t p = wf_guard_skip_ws_cmt(src, start, end);
    if (p >= end || src[p] != '#')
    {
        result = 0u;
    }
    else
    {
        p += 1u;
        while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
        if (p + 6u > end || memcmp(src + p, "ifndef", 6u) != 0 || (p + 6u < end && wf_pp_is_ident_cont(src[p + 6u])))
        {
            result = 0u;
        }
        else
        {
            p += 6u;
            while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
            const uint32_t gs = p;
            while (p < end && wf_pp_is_ident_cont(src[p])) p += 1u;
            const uint32_t glen = p - gs;
            if (glen == 0u)
            {
                result = 0u;
            }
            else
            {
                p = wf_guard_skip_line(src, p, end);

                // Verify next non-ws/comment directive is `#define GUARD`:
                p = wf_guard_skip_ws_cmt(src, p, end);
                if (p >= end || src[p] != '#')
                {
                    result = 0u;
                }
                else
                {
                    p += 1u;
                    while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
                    if (p + 6u > end || memcmp(src + p, "define", 6u) != 0 || (p + 6u < end && wf_pp_is_ident_cont(src[p + 6u])))
                    {
                        result = 0u;
                    }
                    else
                    {
                        p += 6u;
                        while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
                        if (p + glen > end || memcmp(src + p, src + gs, glen) != 0 || (p + glen < end && wf_pp_is_ident_cont(src[p + glen])))
                        {
                            result = 0u;
                        }
                        else
                        {
                            // Verify the opening `#ifndef` stays at depth >= 1 all the way to the final `#endif` (no trailing tokens after it!).
                            uint32_t depth = 1u;
                            bool in_bc = false;
                            p = wf_guard_skip_line(src, p + glen, end);

                            const __m512i v_slash = _mm512_set1_epi8('/');
                            const __m512i v_star = _mm512_set1_epi8('*');
                            const __m512i v_hash = _mm512_set1_epi8('#');
                            const __m512i v_dquot = _mm512_set1_epi8('"');
                            const __m512i v_squot = _mm512_set1_epi8('\'');
                            const __m512i v_d = _mm512_set1_epi8('d');
                            const __m512i v_nl = _mm512_set1_epi8('\n');
                            const __m512i v_bs = _mm512_set1_epi8('\\');

                            // Keep in_bc on the fast path (zero slow-path exits across multiline /*...*/ comments!).
                            while (!done && p + 65u <= end && depth > 0u)
                            {
                                const __m512i cur = _mm512_loadu_si512((const void*)(src + p));
                                const __m512i next = _mm512_loadu_si512((const void*)(src + p + 1u));
                                const __mmask64 slash = _mm512_cmpeq_epi8_mask(cur, v_slash);
                                const __mmask64 next_slash = _mm512_cmpeq_epi8_mask(next, v_slash);
                                const uint64_t opens = _mm512_mask_cmpeq_epi8_mask(slash, next, v_star);
                                const uint64_t closes = _mm512_mask_cmpeq_epi8_mask(next_slash, cur, v_star);
                                const uint64_t pairs = opens | closes;
                                const uint64_t quotes = _mm512_cmpeq_epi8_mask(cur, v_dquot) |
                                                        _mm512_cmpeq_epi8_mask(cur, v_squot);
                                const uint64_t line_stops = (slash & next_slash) | quotes;
                                const __mmask64 hash = _mm512_cmpeq_epi8_mask(cur, v_hash);
                                const uint64_t dirs = _mm512_mask_cmpneq_epi8_mask(hash, next, v_d);
                                const uint64_t overlaps = pairs & ((pairs >> 1) | (UINT64_C(1) << 63));
                                const uint64_t active_mask = UINT64_C(0) - (uint64_t)(((uint32_t)in_bc ^ 1u) | (closes != 0u));
                                if (__builtin_expect((overlaps | (active_mask & (dirs | line_stops))) == 0u, 1))
                                {
                                    in_bc = pairs != 0u ? opens > closes : in_bc;
                                    p += 64u;
                                    continue;
                                }

                                const uint64_t events = dirs | opens | line_stops;
                                uint64_t remaining = UINT64_MAX;
                                bool jumped = false;
                                while (depth > 0u)
                                {
                                    const uint64_t ev = (in_bc ? closes : events) & remaining;
                                    if (ev == 0u) break;
                                    const uint32_t b = (uint32_t)__builtin_ctzll(ev);
                                    const uint32_t hpos = p + b;
                                    if (in_bc || ((opens >> b) & 1u) != 0u)
                                    {
                                        in_bc = !in_bc;
                                        if (b >= 62u)
                                        {
                                            p = hpos + 2u;
                                            jumped = true;
                                            break;
                                        }
                                        remaining = UINT64_MAX << (b + 2u);
                                        continue;
                                    }
                                    if (((line_stops >> b) & 1u) != 0u)
                                    {
                                        const uint8_t lc = src[hpos];
                                        if (lc == '/')
                                        {
                                            const uint64_t nl = (uint64_t)_mm512_cmpeq_epi8_mask(cur, v_nl);
                                            const uint64_t bs = (uint64_t)_mm512_cmpeq_epi8_mask(cur, v_bs);
                                            const uint64_t nl_after = (b <= 61u) ? (nl & (~UINT64_C(0) << (b + 2u))) : 0u;
                                            if (nl_after != 0u)
                                            {
                                                const uint32_t nb = (uint32_t)__builtin_ctzll(nl_after);
                                                const uint64_t between = ((UINT64_C(1) << nb) - 1u) & (~UINT64_C(0) << (b + 2u));
                                                if ((bs & between) == 0u)
                                                {
                                                    if (nb == 63u) { p += 64u; jumped = true; break; }
                                                    remaining = UINT64_MAX << (nb + 1u);
                                                    continue;
                                                }
                                            }
                                            p = wf_guard_skip_line(src, hpos + 2u, end);
                                            jumped = true;
                                            break;
                                        }
                                        if (lc == '"')
                                        {
                                            p = (uint32_t)wf_scan_string(src, (uint64_t)hpos, (uint64_t)end);
                                            jumped = true;
                                            break;
                                        }
                                        if (b <= 60u && src[hpos + 1u] != '\\' && src[hpos + 2u] == '\'')
                                        {
                                            remaining = UINT64_MAX << (b + 3u);
                                            continue;
                                        }
                                        uint32_t qp = hpos + 1u;
                                        while (qp < end)
                                        {
                                            if (src[qp] == '\\' && qp + 1u < end) { qp += 2u; continue; }
                                            if (src[qp] == '\'') { qp += 1u; break; }
                                            if (src[qp] == '\n') break;
                                            qp += 1u;
                                        }
                                        p = qp;
                                        jumped = true;
                                        break;
                                    }
                                    remaining = ev & (ev - 1u);
                                    uint32_t q = hpos + 1u;
                                    uint8_t c0 = src[q];
                                    if (__builtin_expect(c0 != 'e' && c0 != 'i', 0))
                                    {
                                        if (c0 != ' ' && c0 != '\t') continue;
                                        while (q < end && (src[q] == ' ' || src[q] == '\t')) q += 1u;
                                        if (q >= end) break;
                                        c0 = src[q];
                                        if (c0 != 'e' && c0 != 'i') continue;
                                    }
                                    if (__builtin_expect(hpos > start && src[hpos - 1u] != '\n', 0) && !wf_is_line_start_hash(src, hpos)) continue;
                                    uint16_t d2 = 0u;
                                    if (q + 1u < end) memcpy(&d2, src + q, 2u);
                                    if (d2 == (uint16_t)('e' | ('n' << 8)) && q + 5u <= end && memcmp(src + q + 2u, "dif", 3u) == 0 && (q + 5u == end || !wf_pp_is_ident_cont(src[q + 5u])))
                                    {
                                        depth -= 1u;
                                        if (depth == 0u)
                                        {
                                            p = wf_guard_skip_line(src, q + 5u, end);
                                            jumped = true;
                                            break;
                                        }
                                    }
                                    else if (d2 == (uint16_t)('i' | ('f' << 8)))
                                    {
                                        if (q + 2u == end || !wf_pp_is_ident_cont(src[q + 2u]) ||
                                            (q + 5u <= end && memcmp(src + q + 2u, "def", 3u) == 0 && (q + 5u == end || !wf_pp_is_ident_cont(src[q + 5u]))) ||
                                            (q + 6u <= end && memcmp(src + q + 2u, "ndef", 4u) == 0 && (q + 6u == end || !wf_pp_is_ident_cont(src[q + 6u]))))
                                        {
                                            depth += 1u;
                                        }
                                    }
                                    else if (depth == 1u && d2 == (uint16_t)('e' | ('l' << 8)))
                                    {
                                        if ((q + 4u <= end && memcmp(src + q + 2u, "se", 2u) == 0 && (q + 4u == end || !wf_pp_is_ident_cont(src[q + 4u]))) ||
                                            (q + 4u <= end && memcmp(src + q + 2u, "if", 2u) == 0 && (q + 4u == end || !wf_pp_is_ident_cont(src[q + 4u]))))
                                        {
                                            result = 0u;
                                            done = true;
                                            break;
                                        }
                                    }
                                }
                                if (!done)
                                {
                                    if (depth > 0u && !jumped)
                                    {
                                        p += 64u;
                                    }
                                }
                            }
                            if (!done)
                            {
                                // Scalar tail (< 65 bytes remaining):
                                while (p < end && depth > 0u)
                                {
                                    if (in_bc)
                                    {
                                        p = wf_guard_skip_bc(src, p, end);
                                        in_bc = false;
                                        continue;
                                    }
                                    const uint8_t c = src[p];
                                    if (c == '/' && p + 1u < end && src[p + 1u] == '*') { p = wf_guard_skip_bc(src, p + 2u, end); continue; }
                                    if (c == '/' && p + 1u < end && src[p + 1u] == '/') { p = wf_guard_skip_line(src, p + 2u, end); continue; }
                                    if (c == '"' || c == '\'')
                                    {
                                        const uint8_t q = c;
                                        p += 1u;
                                        while (p < end)
                                        {
                                            if (src[p] == '\\' && p + 1u < end) { p += 2u; continue; }
                                            if (src[p] == q) { p += 1u; break; }
                                            if (src[p] == '\n') break;
                                            p += 1u;
                                        }
                                        continue;
                                    }
                                    if (c == '#' && (p == start || wf_is_line_start_hash(src, p)))
                                    {
                                        uint32_t q = p + 1u;
                                        while (q < end && (src[q] == ' ' || src[q] == '\t')) q += 1u;
                                        const uint32_t ds = q;
                                        while (q < end && wf_pp_is_ident_cont(src[q])) q += 1u;
                                        const uint32_t dl = q - ds;
                                        if ((dl == 2u && memcmp(src + ds, "if", 2u) == 0) ||
                                            (dl == 5u && memcmp(src + ds, "ifdef", 5u) == 0) ||
                                            (dl == 6u && memcmp(src + ds, "ifndef", 6u) == 0))
                                        {
                                            depth += 1u;
                                        }
                                        else if (dl == 5u && memcmp(src + ds, "endif", 5u) == 0)
                                        {
                                            depth -= 1u;
                                            p = wf_guard_skip_line(src, q, end);
                                            if (depth == 0u) break;
                                            continue;
                                        }
                                        else if (depth == 1u && ((dl == 4u && memcmp(src + ds, "else", 4u) == 0) ||
                                                                 (dl == 4u && memcmp(src + ds, "elif", 4u) == 0)))
                                        {
                                            result = 0u;
                                            done = true;
                                            break;
                                        }
                                        p = q;
                                        continue;
                                    }
                                    p += 1u;
                                }
                                if (!done)
                                {
                                    if (depth != 0u)
                                    {
                                        result = 0u;
                                    }
                                    else
                                    {
                                        // Check that only whitespace/comments remain after the closing #endif!
                                        p = wf_guard_skip_ws_cmt(src, p, end);
                                        if (p < end)
                                        {
                                            result = 0u;
                                        }
                                        else
                                        {
                                            *out_off = gs;
                                            result = glen;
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
    return result;
}

// ---------------------------------------------------------------------------
// M2.6b: Unguarded Conditional-Dispatch Header (WfCondHeader, e.g. bits/alltypes.h)
// ---------------------------------------------------------------------------

static inline const uint8_t* wf_cond_skip_hws(const uint8_t* p, const uint8_t* e)
{
    while (p < e && (*p == ' ' || *p == '\t')) p += 1u;
    return p;
}

static inline bool wf_cond_has_non_ws(const uint8_t* p, const uint8_t* e)
{
    bool result;
    bool done = false;
    while (p < e)
    {
        const uint8_t c = *p++;
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
        {
            result = true;
            done = true;
            break;
        }
    }
    if (!done)
    {
        result = false;
    }
    return result;
}

static inline bool wf_cond_valid_name(const uint8_t* s, uint32_t len)
{
    bool result;
    if (len == 0u || len > 128u)
    {
        result = false;
    }
    else
    {
        if (len == 7u && memcmp(s, "defined", 7u) == 0)
        {
            result = false;
        }
        else
        {
            if (len == 8u && (memcmp(s, "__LINE__", 8u) == 0 || memcmp(s, "__FILE__", 8u) == 0 ||
                              memcmp(s, "__DATE__", 8u) == 0 || memcmp(s, "__TIME__", 8u) == 0))
            {
                result = false;
            }
            else
            {
                if (len == 11u && memcmp(s, "__COUNTER__", 11u) == 0)
                {
                    result = false;
                }
                else
                {
                    if (len == 11u && memcmp(s, "__VA_ARGS__", 11u) == 0)
                    {
                        result = false;
                    }
                    else
                    {
                        if (len == 13u && memcmp(s, "__BASE_FILE__", 13u) == 0)
                        {
                            result = false;
                        }
                        else
                        {
                            result = true;
                        }
                    }
                }
            }
        }
    }
    return result;
}

static inline bool wf_cond_parse_defined_term(
    const uint8_t** p_io, const uint8_t* e, const uint8_t** out_name, uint32_t* out_len)
{
    bool result;
    bool done = false;
    const uint8_t* p = wf_cond_skip_hws(*p_io, e);
    bool outer_paren = false;
    if (p < e && *p == '(')
    {
        outer_paren = true;
        p = wf_cond_skip_hws(p + 1u, e);
    }
    if ((size_t)(e - p) < 7u || memcmp(p, "defined", 7u) != 0)
    {
        result = false;
    }
    else
    {
        p += 7u;
        if (p < e && wf_pp_is_ident_cont(*p))
        {
            result = false;
        }
        else
        {
            p = wf_cond_skip_hws(p, e);
            bool inner_paren = false;
            if (p < e && *p == '(')
            {
                inner_paren = true;
                p = wf_cond_skip_hws(p + 1u, e);
            }
            if (p >= e || !wf_pp_is_ident_start(*p))
            {
                result = false;
            }
            else
            {
                const uint8_t* const nm = p;
                while (p < e && wf_pp_is_ident_cont(*p)) p += 1u;
                const uint32_t nml = (uint32_t)(p - nm);
                if (!wf_cond_valid_name(nm, nml))
                {
                    result = false;
                }
                else
                {
                    if (inner_paren)
                    {
                        p = wf_cond_skip_hws(p, e);
                        if (p >= e || *p != ')')
                        {
                            result = false;
                            done = true;
                        }
                        else
                        {
                            p += 1u;
                        }
                    }
                    if (!done)
                    {
                        if (outer_paren)
                        {
                            p = wf_cond_skip_hws(p, e);
                            if (p >= e || *p != ')')
                            {
                                result = false;
                                done = true;
                            }
                            else
                            {
                                p += 1u;
                            }
                        }
                        if (!done)
                        {
                            *p_io = p;
                            *out_name = nm;
                            *out_len = nml;
                            result = true;
                        }
                    }
                }
            }
        }
    }
    return result;
}

static bool wf_cond_parse_guard(
    const uint8_t* kw, uint32_t kw_len, const uint8_t* p, const uint8_t* le,
    const uint8_t** out_pos, uint32_t* out_pos_len,
    const uint8_t** out_neg, uint32_t* out_neg_len, bool* out_has_neg)
{
    bool result;
    bool done = false;
    *out_pos = NULL;
    *out_pos_len = 0u;
    *out_neg = NULL;
    *out_neg_len = 0u;
    *out_has_neg = false;
    if (kw_len == 5u && memcmp(kw, "ifdef", 5u) == 0)
    {
        p = wf_cond_skip_hws(p, le);
        if (p >= le || !wf_pp_is_ident_start(*p))
        {
            result = false;
        }
        else
        {
            const uint8_t* const nm = p;
            while (p < le && wf_pp_is_ident_cont(*p)) p += 1u;
            const uint32_t nml = (uint32_t)(p - nm);
            if (!wf_cond_valid_name(nm, nml))
            {
                result = false;
            }
            else
            {
                p = wf_cond_skip_hws(p, le);
                if (p < le && *p != '\n' && *p != '\r' && !(p + 1u < le && p[0] == '/' && p[1] == '/'))
                {
                    result = false;
                }
                else
                {
                    *out_pos = nm;
                    *out_pos_len = nml;
                    result = true;
                }
            }
        }
    }
    else
    {
        if (kw_len != 2u || memcmp(kw, "if", 2u) != 0)
        {
            result = false;
        }
        else
        {
            const uint8_t* pos = NULL;
            uint32_t plen = 0u;
            if (!wf_cond_parse_defined_term(&p, le, &pos, &plen))
            {
                result = false;
            }
            else
            {
                p = wf_cond_skip_hws(p, le);
                if (p + 1u < le && p[0] == '&' && p[1] == '&')
                {
                    p = wf_cond_skip_hws(p + 2u, le);
                    bool wrap_neg = false;
                    if (p < le && *p == '(')
                    {
                        wrap_neg = true;
                        p = wf_cond_skip_hws(p + 1u, le);
                    }
                    if (p >= le || *p != '!')
                    {
                        result = false;
                    }
                    else
                    {
                        p += 1u;
                        const uint8_t* neg = NULL;
                        uint32_t nlen = 0u;
                        if (!wf_cond_parse_defined_term(&p, le, &neg, &nlen))
                        {
                            result = false;
                        }
                        else
                        {
                            if (wrap_neg)
                            {
                                p = wf_cond_skip_hws(p, le);
                                if (p >= le || *p != ')')
                                {
                                    result = false;
                                    done = true;
                                }
                                else
                                {
                                    p += 1u;
                                }
                            }
                            if (!done)
                            {
                                p = wf_cond_skip_hws(p, le);
                                if (p < le && *p != '\n' && *p != '\r' && !(p + 1u < le && p[0] == '/' && p[1] == '/'))
                                {
                                    result = false;
                                }
                                else
                                {
                                    *out_pos = pos;
                                    *out_pos_len = plen;
                                    *out_neg = neg;
                                    *out_neg_len = nlen;
                                    *out_has_neg = true;
                                    result = true;
                                }
                            }
                        }
                    }
                }
                else
                {
                    if (p < le && *p != '\n' && *p != '\r' && !(p + 1u < le && p[0] == '/' && p[1] == '/'))
                    {
                        result = false;
                    }
                    else
                    {
                        *out_pos = pos;
                        *out_pos_len = plen;
                        result = true;
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static void wf_cond_hdr_build_cold(
    WfEngine* eng, WfHdrReplayPool* pool, WfHdrInoSlot* slot, uint32_t src_start, uint32_t src_end)
{
    bool done = false;
    typedef struct WfCondRawItem WfCondRawItem;
    struct WfCondRawItem
    {
        uint32_t start;
        uint32_t end;
        uint8_t kind;
        uint8_t pad[3];
    };
    typedef struct WfCondRawGuard WfCondRawGuard;
    struct WfCondRawGuard
    {
        uint8_t item_slot;
        uint8_t has_neg;
        uint16_t pos_len;
        uint16_t neg_len;
        uint16_t pad;
        uint32_t pos_off;
        uint32_t neg_off;
    };

    slot->cond_state = 255u;
    if (!(!eng->batch_ident_persist || src_end <= src_start || pool->cond_count >= BUSTER_WF_CH_MAX))
    {
        const uint32_t len = src_end - src_start;
        if (!(len < 512u || len > 262144u))
        {
            const uint8_t* const src = eng->src + src_start;
            const uint8_t* const src_end_p = src + len;
            bool ok = true;
            for (uint32_t i = 0u; ok && i + 1u < len; i += 1u)
            {
                const uint8_t c0 = src[i];
                const uint8_t c1 = src[i + 1u];
                if ((c0 == '?' && c1 == '?') || (c0 == '\\' && (c1 == '\n' || c1 == '\r')) || (c0 == '/' && c1 == '*'))
                {
                    ok = false;
                }
                else if (c0 == '_' && c1 == '_' && i + 8u <= len && memcmp(src + i, "__LINE__", 8u) == 0)
                {
                    ok = false;
                }
            }
            if (ok)
            {
                WfCondRawItem raw[BUSTER_WF_CH_ITEMS_MAX];
                WfCondRawGuard raw_g[BUSTER_WF_CH_CONDS_MAX];
                uint32_t item_count = 0u;
                uint32_t cond_count = 0u;
                uint32_t skipped_bytes = 0u;
                uint32_t depth = 0u;
                bool in_cond = false;
                bool in_wrap = false;
                bool in_wrap_inner = false;
                uint32_t wrap_start = 0u;
                WfCondRawGuard wrap_g[8];
                uint32_t wrap_g_count = 0u;
                uint32_t span_start = 0u;
                uint32_t cond_start = 0u;
                uint32_t cond_body_start = 0u;
                WfCondRawGuard cand = { 0 };
                const uint8_t* p = src;
                while (ok && p < src_end_p)
                {
                    const uint8_t* const ls = p;
                    while (p < src_end_p && *p != '\n') p += 1u;
                    if (p < src_end_p) p += 1u;
                    const uint8_t* const le = p;
                    const uint8_t* q = wf_cond_skip_hws(ls, le);
                    if (q < le && *q == '#')
                    {
                        q = wf_cond_skip_hws(q + 1u, le);
                        const uint8_t* const kw = q;
                        while (q < le && wf_pp_is_ident_cont(*q)) q += 1u;
                        const uint32_t kw_len = (uint32_t)(q - kw);
                        if ((kw_len == 7u && memcmp(kw, "include", 7u) == 0) ||
                            (kw_len == 12u && memcmp(kw, "include_next", 12u) == 0) ||
                            (kw_len == 5u && memcmp(kw, "error", 5u) == 0) ||
                            (kw_len == 7u && memcmp(kw, "warning", 7u) == 0) ||
                            (kw_len == 6u && memcmp(kw, "pragma", 6u) == 0) ||
                            (kw_len == 4u && memcmp(kw, "line", 4u) == 0) ||
                            (kw_len == 5u && memcmp(kw, "embed", 5u) == 0))
                        {
                            ok = false;
                        }
                        else if ((kw_len == 2u && memcmp(kw, "if", 2u) == 0) ||
                                 (kw_len == 5u && memcmp(kw, "ifdef", 5u) == 0) ||
                                 (kw_len == 6u && memcmp(kw, "ifndef", 6u) == 0))
                        {
                            if (depth == 0u)
                            {
                                const uint8_t* pos = NULL;
                                uint32_t pos_len = 0u;
                                const uint8_t* neg = NULL;
                                uint32_t neg_len = 0u;
                                bool has_neg = false;
                                if (wf_cond_parse_guard(kw, kw_len, q, le, &pos, &pos_len, &neg, &neg_len, &has_neg))
                                {
                                    in_cond = true;
                                    cond_start = (uint32_t)(ls - src);
                                    cond_body_start = (uint32_t)(le - src);
                                    cand = (WfCondRawGuard){
                                        .item_slot = 0u,
                                        .has_neg = (uint8_t)has_neg,
                                        .pos_len = (uint16_t)pos_len,
                                        .neg_len = (uint16_t)neg_len,
                                        .pad = 0u,
                                        .pos_off = (uint32_t)(pos - src),
                                        .neg_off = has_neg ? (uint32_t)(neg - src) : 0u,
                                    };
                                }
                                else
                                {
                                    in_wrap = true;
                                    in_wrap_inner = false;
                                    wrap_start = (uint32_t)(ls - src);
                                    wrap_g_count = 0u;
                                }
                            }
                            else if (in_cond)
                            {
                                in_cond = false;
                            }
                            else if (in_wrap && depth == 1u)
                            {
                                const uint8_t* pos = NULL;
                                uint32_t pos_len = 0u;
                                const uint8_t* neg = NULL;
                                uint32_t neg_len = 0u;
                                bool has_neg = false;
                                if (wf_cond_parse_guard(kw, kw_len, q, le, &pos, &pos_len, &neg, &neg_len, &has_neg) && wrap_g_count < 8u)
                                {
                                    in_wrap_inner = true;
                                    bool dup = false;
                                    for (uint32_t wi = 0u; wi < wrap_g_count && !dup; wi += 1u)
                                    {
                                        dup = wrap_g[wi].pos_len == pos_len && wrap_g[wi].has_neg == (uint8_t)has_neg &&
                                              wrap_g[wi].neg_len == neg_len &&
                                              memcmp(src + wrap_g[wi].pos_off, pos, pos_len) == 0 &&
                                              (!has_neg || memcmp(src + wrap_g[wi].neg_off, neg, neg_len) == 0);
                                    }
                                    if (!dup)
                                    {
                                        wrap_g[wrap_g_count++] = (WfCondRawGuard){
                                            .item_slot = 0u,
                                            .has_neg = (uint8_t)has_neg,
                                            .pos_len = (uint16_t)pos_len,
                                            .neg_len = (uint16_t)neg_len,
                                            .pad = 0u,
                                            .pos_off = (uint32_t)(pos - src),
                                            .neg_off = has_neg ? (uint32_t)(neg - src) : 0u,
                                        };
                                    }
                                }
                                else
                                {
                                    in_wrap = false;
                                }
                            }
                            else if (in_wrap)
                            {
                                in_wrap = false;
                            }
                            depth += 1u;
                        }
                        else if ((kw_len == 4u && memcmp(kw, "else", 4u) == 0) ||
                                 (kw_len == 4u && memcmp(kw, "elif", 4u) == 0))
                        {
                            if (depth == 0u) ok = false;
                            else if (in_cond) in_cond = false;
                            else if (in_wrap && depth != 1u) in_wrap = false;
                        }
                        else if (kw_len == 5u && memcmp(kw, "endif", 5u) == 0)
                        {
                            if (depth == 0u)
                            {
                                ok = false;
                            }
                            else
                            {
                                depth -= 1u;
                                if (in_wrap && depth == 1u)
                                {
                                    in_wrap_inner = false;
                                }
                                else if (depth == 0u && in_wrap)
                                {
                                    if (wrap_g_count != 0u)
                                    {
                                        const uint32_t after_endif = (uint32_t)(le - src);
                                        if (wrap_start > span_start && wf_cond_has_non_ws(src + span_start, src + wrap_start))
                                        {
                                            ok = item_count < BUSTER_WF_CH_ITEMS_MAX;
                                            if (ok) raw[item_count++] = (WfCondRawItem){ .start = span_start, .end = wrap_start, .kind = BUSTER_WF_CH_SPAN };
                                        }
                                        ok = ok && item_count < BUSTER_WF_CH_ITEMS_MAX && cond_count + wrap_g_count <= BUSTER_WF_CH_CONDS_MAX;
                                        if (ok)
                                        {
                                            const uint8_t islot = (uint8_t)item_count;
                                            raw[item_count++] = (WfCondRawItem){ .start = wrap_start, .end = after_endif, .kind = BUSTER_WF_CH_COND };
                                            for (uint32_t wi = 0u; wi < wrap_g_count; wi += 1u)
                                            {
                                                wrap_g[wi].item_slot = islot;
                                                raw_g[cond_count++] = wrap_g[wi];
                                            }
                                            skipped_bytes += after_endif - wrap_start;
                                            span_start = after_endif;
                                        }
                                    }
                                    in_wrap = false;
                                    in_wrap_inner = false;
                                }
                                else if (depth == 0u && in_cond)
                                {
                                    const uint32_t cond_body_end = (uint32_t)(ls - src);
                                    const uint32_t after_endif = (uint32_t)(le - src);
                                    if (cond_body_end > cond_body_start)
                                    {
                                        if (cond_start > span_start && wf_cond_has_non_ws(src + span_start, src + cond_start))
                                        {
                                            ok = item_count < BUSTER_WF_CH_ITEMS_MAX;
                                            if (ok) raw[item_count++] = (WfCondRawItem){ .start = span_start, .end = cond_start, .kind = BUSTER_WF_CH_SPAN };
                                        }
                                        ok = ok && item_count < BUSTER_WF_CH_ITEMS_MAX && cond_count < BUSTER_WF_CH_CONDS_MAX;
                                        if (ok)
                                        {
                                            cand.item_slot = (uint8_t)item_count;
                                            raw[item_count++] = (WfCondRawItem){ .start = cond_body_start, .end = cond_body_end, .kind = BUSTER_WF_CH_COND };
                                            raw_g[cond_count++] = cand;
                                            skipped_bytes += after_endif - cond_start;
                                            span_start = after_endif;
                                        }
                                    }
                                    in_cond = false;
                                }
                            }
                        }
                        else if (in_wrap && !in_wrap_inner)
                        {
                            in_wrap = false;
                        }
                    }
                    else if (in_wrap && !in_wrap_inner && wf_cond_has_non_ws(ls, le))
                    {
                        in_wrap = false;
                    }
                }
                if (ok && depth == 0u && span_start < len && wf_cond_has_non_ws(src + span_start, src_end_p))
                {
                    ok = item_count < BUSTER_WF_CH_ITEMS_MAX;
                    if (ok) raw[item_count++] = (WfCondRawItem){ .start = span_start, .end = len, .kind = BUSTER_WF_CH_SPAN };
                }
                if (!(!ok || depth != 0u || cond_count < 4u || skipped_bytes * 2u < len || item_count == 0u))
                {
                    // Inspect all unconditional spans to detect pure simple #define/#undef sets for O(1) repeat no-op exit.
                    bool pure_du = true;
                    uint32_t du_offs[BUSTER_WF_CH_DU_MAX];
                    uint16_t du_lens[BUSTER_WF_CH_DU_MAX];
                    uint32_t du_count = 0u;
                    for (uint32_t i = 0u; pure_du && i < item_count; i += 1u)
                    {
                        if (raw[i].kind != BUSTER_WF_CH_SPAN) continue;
                        const uint8_t* sp = src + raw[i].start;
                        const uint8_t* const se = src + raw[i].end;
                        while (pure_du && sp < se)
                        {
                            const uint8_t* const sls = sp;
                            while (sp < se && *sp != '\n') sp += 1u;
                            if (sp < se) sp += 1u;
                            const uint8_t* const sle = sp;
                            const uint8_t* sq = wf_cond_skip_hws(sls, sle);
                            if (sq >= sle || *sq == '\n' || *sq == '\r') continue;
                            if (*sq != '#') { pure_du = false; break; }
                            sq = wf_cond_skip_hws(sq + 1u, sle);
                            const uint8_t* const kw = sq;
                            while (sq < sle && wf_pp_is_ident_cont(*sq)) sq += 1u;
                            const uint32_t kwl = (uint32_t)(sq - kw);
                            const bool is_du = (kwl == 6u && memcmp(kw, "define", 6u) == 0) || (kwl == 5u && memcmp(kw, "undef", 5u) == 0);
                            sq = wf_cond_skip_hws(sq, sle);
                            const uint8_t* const nm = sq;
                            if (!is_du || sq >= sle || !wf_pp_is_ident_start(*sq)) { pure_du = false; break; }
                            while (sq < sle && wf_pp_is_ident_cont(*sq)) sq += 1u;
                            const uint32_t nml = (uint32_t)(sq - nm);
                            if (!wf_cond_valid_name(nm, nml)) { pure_du = false; break; }
                            bool seen = false;
                            for (uint32_t di = 0u; di < du_count && !seen; di += 1u)
                            {
                                seen = du_lens[di] == nml && memcmp(src + du_offs[di], nm, nml) == 0;
                            }
                            if (!seen)
                            {
                                if (du_count < BUSTER_WF_CH_DU_MAX)
                                {
                                    du_offs[du_count] = (uint32_t)(nm - src);
                                    du_lens[du_count] = (uint16_t)nml;
                                    du_count += 1u;
                                }
                                else
                                {
                                    pure_du = false;
                                }
                            }
                        }
                    }
                    if (!pure_du) du_count = 0u;

                    const uint32_t cidx = pool->cond_count;
                    WfCondHeader* const ch = &pool->conds[cidx];
                    memset(ch, 0, sizeof(*ch));
                    ch->batch_epoch = eng->batch_ident_epoch;
                    ch->item_count = (uint16_t)item_count;
                    ch->cond_count = (uint16_t)cond_count;
                    for (uint32_t i = 0u; i < item_count; i += 1u)
                    {
                        ch->items[i] = (WfCondItem){
                            .src_start = src_start + raw[i].start,
                            .src_end = src_start + raw[i].end,
                            .kind = raw[i].kind,
                            .pad = { 0 },
                        };
                    }
                    for (uint32_t bi = 0u; bi < cond_count; bi += 1u)
                    {
                        const WfCondRawGuard* const rg = &raw_g[bi];
                        const uint32_t pid = wf_pp_intern_raw(eng, src + rg->pos_off, rg->pos_len);
                        if (pid == 0u || pid >= BUSTER_WF_MAX_IDENTS)
                        {
                            done = true;
                            break;
                        }
                        uint32_t nid = 0u;
                        if (rg->has_neg != 0u)
                        {
                            nid = wf_pp_intern_raw(eng, src + rg->neg_off, rg->neg_len);
                            if (nid == 0u || nid >= BUSTER_WF_MAX_IDENTS)
                            {
                                done = true;
                                break;
                            }
                        }
                        ch->pos_id[bi] = pid;
                        ch->neg_id[bi] = nid;
                        ch->pos_word[bi] = pid >> 6;
                        ch->pos_bit[bi] = UINT64_C(1) << (pid & 63u);
                        ch->item_slot[bi] = rg->item_slot;
                    }
                    if (!done)
                    {
                        // Zero-pad SIMD tail lanes (pos_word=0, pos_bit=0 -> never hits).
                        for (uint32_t bi = cond_count; bi < ((cond_count + 7u) & ~7u) && bi < BUSTER_WF_CH_CONDS_MAX; bi += 1u)
                        {
                            ch->pos_word[bi] = 0u;
                            ch->pos_bit[bi] = 0u;
                        }
                        bool du_ok = du_count > 0u;
                        for (uint32_t di = 0u; du_ok && di < du_count; di += 1u)
                        {
                            const uint32_t did = wf_pp_intern_raw(eng, src + du_offs[di], du_lens[di]);
                            if (did == 0u || did >= BUSTER_WF_MAX_IDENTS) du_ok = false;
                            else ch->du_ids[di] = did;
                        }
                        ch->du_count = du_ok ? (uint8_t)du_count : 0u;
                        pool->cond_count = cidx + 1u;
                        slot->cond_state = (uint8_t)(cidx + 1u);
                    }
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static bool wf_cond_hdr_try_cold(
    WfEngine* eng, uint64_t dev, uint64_t ino, uint32_t src_start, uint32_t src_end,
    uint32_t path_off, uint32_t path_len, uint32_t dir_idx, uint64_t resume_pos,
    bool allow_build, uint64_t* out_pos)
{
    bool result;
    bool done = false;
    if (!eng->batch_ident_persist || eng->pp_deferred_macro || src_start < BUSTER_WF_VFS_ARENA_BASE || eng->hdr_pool == NULL)
    {
        result = false;
    }
    else
    {
        WfHdrReplayPool* const pool = eng->hdr_pool;
        uint32_t hslot = wf_hdr_ino_hash(dev, ino);
        WfHdrInoSlot* target = NULL;
        for (uint32_t pr = 0u; pr < 64u; pr += 1u)
        {
            WfHdrInoSlot* const s = &pool->ino_ht[hslot];
            if (s->dev == 0u && s->ino == 0u)
            {
                result = false;
                done = true;
                break;
            }
            if (s->dev == dev && s->ino == ino) { target = s; break; }
            hslot = (hslot + 1u) & (BUSTER_WF_HR_INO_HT - 1u);
        }
        if (!done)
        {
            if (target == NULL)
            {
                result = false;
            }
            else
            {
                if (target->cond_state == 0u)
                {
                    if (!allow_build || target->var_count == 0u)
                    {
                        result = false;
                        done = true;
                    }
                    else
                    {
                        wf_cond_hdr_build_cold(eng, pool, target, src_start, src_end);
                    }
                }
                if (!done)
                {
                    const uint8_t cs = target->cond_state;
                    if (cs == 0u || cs > BUSTER_WF_CH_MAX)
                    {
                        result = false;
                    }
                    else
                    {
                        const uint32_t cidx = (uint32_t)cs - 1u;
                        const WfCondHeader* const ch = &pool->conds[cidx];
                        if (__builtin_expect(ch->batch_epoch != eng->batch_ident_epoch, 0))
                        {
                            result = false;
                        }
                        else
                        {
                            const uint64_t* const def_bits = eng->is_defined_bits;
                            const uint32_t ccount = ch->cond_count;
                            uint64_t active_items[4] = { 0u, 0u, 0u, 0u };
                            bool any_cond = false;

                            if (__builtin_expect(!eng->hdr_rec_active, 1))
                            {
                                // 8-wide AVX-512 bitset gather over is_defined_bits for BOTH pos_id AND neg_id (skips already-defined blocks branch-free!).
                                const __m256i v_z256 = _mm256_setzero_si256();
                                const __m512i v_z512 = _mm512_setzero_si512();
                                const __m512i v_one64 = _mm512_set1_epi64(1);
                                const __m512i v_63_64 = _mm512_set1_epi64(63);
                                for (uint32_t bi = 0u; bi < ccount; bi += 8u)
                                {
                                    const __m256i vw = _mm256_loadu_si256((const void*)(ch->pos_word + bi));
                                    const __m512i vb = _mm512_i32gather_epi64(vw, (const void*)def_bits, 8);
                                    const __m512i vm = _mm512_load_si512((const void*)(ch->pos_bit + bi));
                                    uint32_t hit = (uint32_t)_mm512_test_epi64_mask(vb, vm);
                                    if (hit != 0u)
                                    {
                                        if (bi + 8u > ccount) hit &= (1u << (ccount - bi)) - 1u;
                                        const __m256i v_nid = _mm256_loadu_si256((const void*)(ch->neg_id + bi));
                                        const __mmask8 km_neg = _mm256_mask_cmpneq_epi32_mask((__mmask8)hit, v_nid, v_z256);
                                        if (km_neg != 0u)
                                        {
                                            const __m512i v_nb = _mm512_mask_i32gather_epi64(v_z512, km_neg, _mm256_srli_epi32(v_nid, 6), (const void*)def_bits, 8);
                                            const __m512i v_nbit = _mm512_sllv_epi64(v_one64, _mm512_and_si512(_mm512_cvtepu32_epi64(v_nid), v_63_64));
                                            hit &= ~(uint32_t)_mm512_mask_test_epi64_mask(km_neg, v_nb, v_nbit);
                                        }
                                        while (hit != 0u)
                                        {
                                            const uint32_t idx = bi + (uint32_t)__builtin_ctz(hit);
                                            hit &= hit - 1u;
                                            const uint32_t islot = ch->item_slot[idx];
                                            active_items[islot >> 6] |= UINT64_C(1) << (islot & 63u);
                                            any_cond = true;
                                        }
                                    }
                                }
                            }
                            else
                            {
                                // Inside an outer recorded header: record exact macro dependencies for every guard into the parent recorder.
                                for (uint32_t bi = 0u; bi < ccount; bi += 1u)
                                {
                                    const uint32_t pid = ch->pos_id[bi];
                                    const bool pdef = ((def_bits[pid >> 6] >> (pid & 63u)) & 1u) != 0u;
                                    wf_hdr_rec_dep_id_cold(eng, pid, pdef ? 2u : 0u, 0u);
                                    if (pdef)
                                    {
                                        const uint32_t nid = ch->neg_id[bi];
                                        if (nid != 0u)
                                        {
                                            const bool ndef = ((def_bits[nid >> 6] >> (nid & 63u)) & 1u) != 0u;
                                            wf_hdr_rec_dep_id_cold(eng, nid, ndef ? 2u : 0u, 0u);
                                            if (!ndef)
                                            {
                                                const uint32_t islot = ch->item_slot[bi];
                                                active_items[islot >> 6] |= UINT64_C(1) << (islot & 63u);
                                                any_cond = true;
                                            }
                                        }
                                        else
                                        {
                                            const uint32_t islot = ch->item_slot[bi];
                                            active_items[islot >> 6] |= UINT64_C(1) << (islot & 63u);
                                            any_cond = true;
                                        }
                                    }
                                }
                            }

                            // Repeat no-op exit: if no conditional blocks fired and all pure #define/#undef symbols still match post-run state!
                            if (!any_cond && ch->du_count > 0u && (eng->cond_ran_mask & (UINT32_C(1) << cidx)) != 0u)
                            {
                                bool noop_skip = true;
                                const uint16_t dmask = eng->cond_ran_du_def_mask[cidx];
                                for (uint32_t di = 0u; di < (uint32_t)ch->du_count; di += 1u)
                                {
                                    const uint32_t did = ch->du_ids[di];
                                    const bool is_def = ((def_bits[did >> 6] >> (did & 63u)) & 1u) != 0u;
                                    const bool was_def = ((dmask >> di) & 1u) != 0u;
                                    if (is_def != was_def) { noop_skip = false; break; }
                                    if (is_def)
                                    {
                                        const uint32_t mid = (((eng->is_macro_bits[did >> 6] >> (did & 63u)) & 1u) != 0u) ? eng->macro_of_ident[did] : 0u;
                                        const uint64_t dh = mid != 0u ? eng->macro_def_hash[mid] : 0u;
                                        if (dh != eng->cond_ran_du_hash[cidx][di]) { noop_skip = false; break; }
                                    }
                                }
                                if (noop_skip)
                                {
                                    if (__builtin_expect(eng->hdr_rec_active, 0))
                                    {
                                        for (uint32_t di = 0u; di < (uint32_t)ch->du_count; di += 1u)
                                        {
                                            const uint32_t did = ch->du_ids[di];
                                            const bool was_def = ((dmask >> di) & 1u) != 0u;
                                            if (!was_def)
                                            {
                                                wf_hdr_rec_dep_id_cold(eng, did, 0u, 0u);
                                            }
                                            else
                                            {
                                                const uint32_t mid = (((eng->is_macro_bits[did >> 6] >> (did & 63u)) & 1u) != 0u) ? eng->macro_of_ident[did] : 0u;
                                                wf_hdr_rec_dep_id_cold(eng, did, mid != 0u ? 1u : 2u, eng->cond_ran_du_hash[cidx][di]);
                                            }
                                        }
                                    }
                                    *out_pos = resume_pos;
                                    result = true;
                                    done = true;
                                }
                            }
                            if (!done)
                            {
                                // Splice active items contiguously into per-TU src_arena with BUSTER_WF_SRC_PAD zero tail.
                                uint32_t total_bytes = 0u;
                                for (uint32_t i = 0u; i < (uint32_t)ch->item_count; i += 1u)
                                {
                                    const WfCondItem* const it = &ch->items[i];
                                    if (it->kind == BUSTER_WF_CH_SPAN || (((active_items[i >> 6] >> (i & 63u)) & 1u) != 0u))
                                    {
                                        total_bytes += (it->src_end - it->src_start) + 1u;
                                    }
                                }
                                if (total_bytes == 0u)
                                {
                                    *out_pos = resume_pos;
                                    result = true;
                                }
                                else
                                {
                                    const uint32_t aligned_off = (eng->src_arena_used + 7u) & ~7u;
                                    if ((uint64_t)aligned_off + (uint64_t)total_bytes + (uint64_t)BUSTER_WF_SRC_PAD + 256u > (uint64_t)BUSTER_WF_VFS_ARENA_BASE)
                                    {
                                        result = false;
                                    }
                                    else
                                    {
                                        const uint32_t s0 = wf_src_arena_alloc_cold(eng, total_bytes + BUSTER_WF_SRC_PAD);
                                        if (eng->failed)
                                        {
                                            result = false;
                                        }
                                        else
                                        {
                                            uint32_t cur = s0;
                                            for (uint32_t i = 0u; i < (uint32_t)ch->item_count; i += 1u)
                                            {
                                                const WfCondItem* const it = &ch->items[i];
                                                if (it->kind == BUSTER_WF_CH_SPAN || (((active_items[i >> 6] >> (i & 63u)) & 1u) != 0u))
                                                {
                                                    const uint32_t slen = it->src_end - it->src_start;
                                                    if (slen > 0u)
                                                    {
                                                        memcpy(eng->src_arena + cur, eng->src + it->src_start, slen);
                                                        cur += slen;
                                                        if (eng->src_arena[cur - 1u] != '\n') eng->src_arena[cur++] = '\n';
                                                    }
                                                }
                                            }
                                            memset(eng->src_arena + cur, 0, BUSTER_WF_SRC_PAD);

                                            eng->inc_stack[eng->inc_depth].saved_pos = (uint32_t)resume_pos;
                                            eng->inc_depth += 1u;
                                            WfIncFrame* const nf = &eng->inc_stack[eng->inc_depth];
                                            nf->src_start = s0;
                                            nf->src_end = cur;
                                            nf->saved_pos = s0;
                                            nf->line_off = s0;
                                            nf->line_num = 1;
                                            nf->dir_idx = dir_idx;
                                            nf->file_path_off = path_off;
                                            nf->file_path_len = path_len;
                                            nf->virt_file_off = path_off;
                                            nf->virt_file_len = path_len;
                                            nf->quoted_file_len = 0u;
                                            nf->if_depth_base = eng->pp_if_depth;
                                            nf->hdr_idx = -1;
                                            eng->cur_src_start = s0;
                                            eng->cur_src_end = cur;
                                            if (ch->du_count > 0u)
                                            {
                                                eng->cond_active_cidx = (uint8_t)cidx;
                                                eng->cond_active_inc_depth = (uint8_t)eng->inc_depth;
                                            }
                                            *out_pos = (uint64_t)s0;
                                            result = true;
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
    return result;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_push_cached_hdr_cold(WfEngine* eng, int32_t hit, uint32_t dir_idx, uint64_t resume_pos, bool allow_replay)
{
    uint64_t result;
    bool done = false;
    WfHdrCacheEntry* const ce = &eng->hdr_cache[hit];
    if (!ce->pragma_once && !ce->guard_checked)
    {
        ce->guard_checked = true;
        uint32_t goff = 0u;
        uint32_t glen = 0u;
        if (ce->vfs_idx >= 0 && eng->vfs_entries[ce->vfs_idx].guard_checked)
        {
            goff = eng->vfs_entries[ce->vfs_idx].guard_off;
            glen = eng->vfs_entries[ce->vfs_idx].guard_len;
        }
        else
        {
            glen = wf_pp_detect_guard_cold(eng, ce->src_start, ce->src_end, &goff);
            if (ce->vfs_idx >= 0)
            {
                WfVfsEntry* const ve = &eng->vfs_entries[ce->vfs_idx];
                ve->guard_checked = true;
                ve->guard_off = glen > 0u ? goff : 0u;
                ve->guard_len = (uint16_t)(glen < 65535u ? glen : 0u);
            }
        }
        ce->guard_id = glen > 0u ? wf_pp_intern_raw(eng, eng->src + goff, glen) : 0u;
    }
    if (ce->pragma_once)
    {
        if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_abort_cold(eng);
        result = resume_pos;
    }
    else
    {
        if (ce->guard_id != 0u)
        {
            if (wf_pp_id_is_defined(eng, ce->guard_id))
            {
                if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_dep_id_cold(eng, ce->guard_id, 2u, 0u);
                result = resume_pos;
                done = true;
            }
            else
            {
                if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_dep_id_cold(eng, ce->guard_id, 0u, 0u);
            }
        }
        if (!done)
        {
            if (allow_replay && wf_hdr_replay_on(eng) && !eng->pp_deferred_macro)
            {
                uint64_t cpos = 0u;
                if (wf_cond_hdr_try_cold(eng, ce->dev, ce->ino, ce->src_start, ce->src_end, ce->path_off, ce->path_len, dir_idx, resume_pos, false, &cpos))
                {
                    result = cpos;
                    done = true;
                }
                else
                {
                    const WfHdrVariant* const rv = wf_hdr_try_match_cold(eng, ce->dev, ce->ino, dir_idx);
                    if (rv != NULL)
                    {
                        eng->hdr_replay_var = rv;
                        eng->lex_stopped_at_dir = true;
                        result = resume_pos;
                        done = true;
                    }
                    else
                    {
                        if (wf_cond_hdr_try_cold(eng, ce->dev, ce->ino, ce->src_start, ce->src_end, ce->path_off, ce->path_len, dir_idx, resume_pos, true, &cpos))
                        {
                            result = cpos;
                            done = true;
                        }
                    }
                }
            }
            if (!done)
            {
                if (eng->hdr_rec_active && ce->src_start < BUSTER_WF_VFS_ARENA_BASE) wf_hdr_rec_abort_cold(eng);
                eng->inc_stack[eng->inc_depth].saved_pos = (uint32_t)resume_pos;
                eng->inc_depth += 1u;
                WfIncFrame* const nf = &eng->inc_stack[eng->inc_depth];
                nf->src_start = ce->src_start;
                nf->src_end = ce->src_end;
                nf->saved_pos = ce->src_start;
                nf->line_off = ce->src_start;
                nf->line_num = 1;
                nf->dir_idx = dir_idx;
                nf->file_path_off = ce->path_off;
                nf->file_path_len = ce->path_len;
                nf->virt_file_off = ce->path_off;
                nf->virt_file_len = ce->path_len;
                nf->quoted_file_len = 0u;
                nf->if_depth_base = eng->pp_if_depth;
                nf->hdr_idx = hit;
                eng->cur_src_start = ce->src_start;
                eng->cur_src_end = ce->src_end;
                if (allow_replay && wf_hdr_replay_on(eng) && eng->inc_depth >= 1u && eng->inc_depth <= BUSTER_WF_HR_REC_STACK &&
                    !eng->pp_deferred_macro && ce->src_start >= BUSTER_WF_VFS_ARENA_BASE)
                {
                    wf_hdr_rec_start_cold(eng, ce->dev, ce->ino, dir_idx, eng->hdr_cache_count);
                }
                result = (uint64_t)ce->src_start;
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_push_fd_cold(WfEngine* eng, int fd, const char* full_path, uint32_t dir_idx, uint64_t resume_pos, bool allow_replay)
{
    uint64_t result;
    bool done = false;
    if (__builtin_expect(eng->inc_depth + 1u >= BUSTER_WF_MAX_INC_DEPTH, 0))
    {
        wf_fail_cold(eng, "include nesting depth exceeded");
        (void)close(fd);
        result = resume_pos;
    }
    else
    {
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_size < 0)
        {
            (void)close(fd);
            result = resume_pos;
        }
        else
        {
            // Look up in current-TU (dev, ino) header cache:
            int32_t hit = -1;
            for (uint32_t i = 0u; i < eng->hdr_cache_count; i += 1u)
            {
                if (eng->hdr_cache[i].dev == (uint64_t)st.st_dev && eng->hdr_cache[i].ino == (uint64_t)st.st_ino)
                {
                    hit = (int32_t)i;
                    break;
                }
            }

            if (hit >= 0)
            {
                (void)close(fd);
                result = wf_pp_push_cached_hdr_cold(eng, hit, dir_idx, resume_pos, allow_replay);
            }
            else
            {
                if (allow_replay && wf_hdr_replay_on(eng) && !eng->pp_deferred_macro)
                {
                    const WfHdrVariant* const rv = wf_hdr_try_match_cold(eng, (uint64_t)st.st_dev, (uint64_t)st.st_ino, dir_idx);
                    if (rv != NULL)
                    {
                        (void)close(fd);
                        eng->hdr_replay_var = rv;
                        eng->lex_stopped_at_dir = true;
                        result = resume_pos;
                        done = true;
                    }
                }
                if (!done)
                {
                    // Check if persistent VFS already holds this exact (dev, ino) file bytes (zero read + zero copy!).
                    uint32_t start = 0u;
                    uint32_t got = 0u;
                    uint32_t poff = 0u;
                    uint32_t plen = 0u;
                    bool reused_vfs = false;
                    int16_t found_vidx = -1;
                    for (uint32_t vi = 0u; vi < eng->vfs_count; vi += 1u)
                    {
                        const WfVfsEntry* const ve = &eng->vfs_entries[vi];
                        if (ve->dev == (uint64_t)st.st_dev && ve->ino == (uint64_t)st.st_ino)
                        {
                            start = ve->src_start;
                            got = ve->src_end - ve->src_start;
                            poff = ve->path_off;
                            plen = ve->path_len;
                            found_vidx = (int16_t)vi;
                            reused_vfs = true;
                            (void)close(fd);
                            break;
                        }
                    }

                    if (!reused_vfs)
                    {
                        const uint32_t fsz = (uint32_t)st.st_size;
                        bool mapped_inc = false;
                        if (!eng->batch_mode && !eng->hdr_cache_enabled && S_ISREG(st.st_mode) &&
                            fsz >= 65536u && fsz < (UINT32_C(64) << 20))
                        {
                            const uint32_t map_len = (fsz + 4095u) & ~4095u;
                            const uint32_t reserve = map_len + 4096u;
                            const uint32_t vfs_hi = eng->vfs_used > eng->vfs_hole_end ? eng->vfs_used : eng->vfs_hole_end;
                            const uint32_t vfs_top = BUSTER_WF_VFS_ARENA_BASE + vfs_hi;
                            if (eng->src_map_limit >= vfs_top + reserve + 65536u)
                            {
                                const uint32_t at = (eng->src_map_limit - reserve) & ~4095u;
                                void* const m = mmap(eng->src_arena + at, (size_t)fsz, PROT_READ, MAP_PRIVATE | MAP_FIXED, fd, 0);
                                if (m != MAP_FAILED)
                                {
                                    eng->src_map_limit = at;
                                    start = at;
                                    got = fsz;
                                    mapped_inc = true;
                                    (void)close(fd);
                                }
                            }
                        }
                        if (!mapped_inc)
                        {
                            start = wf_vfs_arena_alloc_cold(eng, fsz + BUSTER_WF_SRC_PAD, 64u);
                            if (start == 0u)
                            {
                                start = wf_src_arena_alloc_cold(eng, fsz + BUSTER_WF_SRC_PAD);
                            }
                            if (eng->failed)
                            {
                                (void)close(fd);
                                result = resume_pos;
                                done = true;
                            }
                            else
                            {
                                while (got < fsz)
                                {
                                    const ssize_t r = read(fd, eng->src_arena + start + got, (size_t)(fsz - got));
                                    if (r <= 0) break;
                                    got += (uint32_t)r;
                                }
                                (void)close(fd);
                                memset(eng->src_arena + start + got, 0, BUSTER_WF_SRC_PAD);
                            }
                        }
                        if (!done)
                        {
                            plen = (uint32_t)strlen(full_path);
                            poff = start >= BUSTER_WF_VFS_ARENA_BASE
                                       ? wf_vfs_arena_copy_str_cold(eng, (const uint8_t*)full_path, plen)
                                       : 0u;
                            if (poff == 0u)
                            {
                                poff = wf_src_arena_copy_str_cold(eng, (const uint8_t*)full_path, plen);
                            }
                        }
                    }
                    if (!done)
                    {
                        int32_t cidx = -1;
                        if (__builtin_expect(eng->hdr_cache_count < BUSTER_WF_MAX_HDR_CACHE, 1))
                        {
                            cidx = (int32_t)eng->hdr_cache_count++;
                            eng->hdr_cache[cidx] = (WfHdrCacheEntry){
                                .dev = (uint64_t)st.st_dev,
                                .ino = (uint64_t)st.st_ino,
                                .src_start = start,
                                .src_end = start + got,
                                .path_off = poff,
                                .path_len = plen,
                                .req_off = 0u,
                                .req_hash = 0u,
                                .req_len = 0u,
                                .req_angled = false,
                                .pragma_once = false,
                                .guard_checked = false,
                                .vfs_idx = found_vidx,
                                .dir_idx = dir_idx,
                                .guard_id = 0u,
                            };
                        }
                        else
                        {
                            wf_fail_cold(eng, "header cache capacity exceeded");
                        }

                        eng->inc_stack[eng->inc_depth].saved_pos = (uint32_t)resume_pos;
                        eng->inc_depth += 1u;
                        WfIncFrame* const nf = &eng->inc_stack[eng->inc_depth];
                        nf->src_start = start;
                        nf->src_end = start + got;
                        nf->saved_pos = start;
                        nf->line_off = start;
                        nf->line_num = 1;
                        nf->dir_idx = dir_idx;
                        nf->file_path_off = poff;
                        nf->file_path_len = plen;
                        nf->virt_file_off = poff;
                        nf->virt_file_len = plen;
                        nf->quoted_file_len = 0u;
                        nf->if_depth_base = eng->pp_if_depth;
                        nf->hdr_idx = cidx;
                        eng->cur_src_start = start;
                        eng->cur_src_end = start + got;
                        result = (uint64_t)start;
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_push_file_by_path_cold(WfEngine* eng, const char* full_path, uint32_t dir_idx, uint64_t resume_pos)
{
    uint64_t result;
    const int fd = open(full_path, O_RDONLY);
    if (fd < 0)
    {
        result = resume_pos;
    }
    else
    {
        result = wf_pp_push_fd_cold(eng, fd, full_path, dir_idx, resume_pos, false);
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_handle_include_impl_cold(WfEngine* eng, uint64_t q, uint64_t next, bool is_next)
{
    uint64_t result;
    bool done = false;
    if (__builtin_expect(eng->hdr_rec_active && is_next && eng->hdr_rec != NULL, 0))
    {
        eng->hdr_rec->used_inc_next = true;
    }
    const uint8_t* const src = eng->src;
    uint64_t p = wf_pp_skip_ws(src, q, next);
    if (p >= next)
    {
        result = next;
    }
    else
    {
        char name[512];
        bool is_angled = false;

        if (src[p] == '"' || src[p] == '<')
        {
            is_angled = (src[p] == '<');
            const uint8_t close_ch = is_angled ? '>' : '"';
            p += 1u;
            uint32_t w = 0u;
            while (p < next && src[p] != close_ch && src[p] != '\n' && w + 1u < sizeof(name))
            {
                name[w++] = (char)src[p++];
            }
            name[w] = '\0';
        }
        else
        {
            // Computed `#include MACRO`: macro-expand the rest of the line!
            uint8_t sbuf[1024 + 64];
            const uint32_t sl = wf_pp_copy_spliced_cold(src, p, next, sbuf, 1024u);
            WfPpTok raw[128];
            WfPpTok exp[128];
            const uint32_t nr = wf_pp_lex_buffer_cold(eng, sbuf, sl, (uint32_t)p, false, raw, 128u);
            const uint32_t ne = wf_pp_expand_stream_cold(eng, raw, nr, exp, 128u, false, NULL);
            if (ne == 0u)
            {
                result = next;
                done = true;
            }
            else
            {
                if (exp[0].kind == WF_TOK_STR)
                {
                    is_angled = false;
                    const uint32_t soff = exp[0].data;
                    const uint64_t send = wf_scan_string(eng->src, soff, eng->src_arena_cap);
                    const uint32_t inner = send > soff + 2u ? (uint32_t)(send - soff - 2u) : 0u;
                    const uint32_t cp = inner + 1u < sizeof(name) ? inner : (uint32_t)sizeof(name) - 1u;
                    memcpy(name, eng->src + soff + 1u, cp);
                    name[cp] = '\0';
                }
                else if (exp[0].kind == WF_TOK_LT)
                {
                    is_angled = true;
                    uint32_t w = 0u;
                    for (uint32_t i = 1u; i < ne && exp[i].kind != WF_TOK_GT && w + 16u < sizeof(name); i += 1u)
                    {
                        w += wf_pp_spell_tok_cold(eng, &exp[i], (uint8_t*)(name + w), (uint32_t)sizeof(name) - 1u - w);
                    }
                    name[w] = '\0';
                }
                else
                {
                    result = next;
                    done = true;
                }
            }
        }
        if (!done)
        {
            if (name[0] == '\0')
            {
                result = next;
            }
            else
            {
                const uint32_t nlen = (uint32_t)strlen(name);
                const uint32_t nhash = !is_next ? wf_pp_hash_name(name, nlen) : 0u;
                if (is_angled && !is_next)
                {
                    // Zero-syscall fast-path cache lookup for repeat `#include <...>` system headers in this TU!
                    for (uint32_t i = 0u; i < eng->hdr_cache_count; i += 1u)
                    {
                        const WfHdrCacheEntry* const ce = &eng->hdr_cache[i];
                        if (ce->req_angled && ce->req_hash == nhash && (uint32_t)ce->req_len == nlen &&
                            memcmp(eng->src_arena + ce->req_off, name, nlen) == 0)
                        {
                            result = wf_pp_push_cached_hdr_cold(eng, (int32_t)i, ce->dir_idx, next, true);
                            done = true;
                            break;
                        }
                    }
                }
                if (!done)
                {
                    // Persistent zero-copy cross-TU VFS cache lookup (zero openat/fstat/read/close/memcpy!).
                    const uint8_t* cdp = NULL;
                    uint32_t cdlen = 0u;
                    uint32_t cdh = 0u;
                    uint32_t vslot = 0u;
                    if (!is_next)
                    {
                        if (!is_angled)
                        {
                            const WfIncFrame* const cur = &eng->inc_stack[eng->inc_depth];
                            cdp = eng->src_arena + cur->file_path_off;
                            const uint32_t flen = cur->file_path_len;
                            uint32_t slash = flen;
                            while (slash > 0u && cdp[slash - 1u] != '/') slash -= 1u;
                            cdlen = slash;
                            if (cdlen > 0u) cdh = wf_pp_hash_name((const char*)cdp, cdlen);
                        }
                        const uint32_t vkey = nhash ^ (cdh * UINT32_C(0x9e3779b1)) ^ (is_angled ? UINT32_C(0x55555555) : 0u);
                        vslot = vkey & (BUSTER_WF_VFS_HT_SIZE - 1u);
                        for (uint32_t pr = 0u; !done && pr < 32u; pr += 1u)
                        {
                            const uint16_t eidx = eng->vfs_ht[vslot];
                            if (eidx == 0u) break;
                            const WfVfsEntry* const ve = &eng->vfs_entries[eidx - 1u];
                            if (ve->req_angled == is_angled && ve->req_hash == nhash && (uint32_t)ve->req_len == nlen &&
                                ve->cur_dir_hash == cdh && (uint32_t)ve->cur_dir_len == cdlen &&
                                memcmp(eng->src_arena + ve->req_off, name, nlen) == 0 &&
                                (cdlen == 0u || memcmp(eng->src_arena + ve->cur_dir_off, cdp, cdlen) == 0))
                            {
                                if (__builtin_expect(eng->inc_depth + 1u >= BUSTER_WF_MAX_INC_DEPTH, 0))
                                {
                                    wf_fail_cold(eng, "include nesting depth exceeded");
                                    result = next;
                                    done = true;
                                    break;
                                }
                                for (uint32_t hi = 0u; hi < eng->hdr_cache_count; hi += 1u)
                                {
                                    if (eng->hdr_cache[hi].dev == ve->dev && eng->hdr_cache[hi].ino == ve->ino)
                                    {
                                        result = wf_pp_push_cached_hdr_cold(eng, (int32_t)hi, ve->dir_idx, next, true);
                                        done = true;
                                        break;
                                    }
                                }
                                if (!done)
                                {
                                    if (ve->guard_checked && ve->guard_len > 0u &&
                                        wf_is_macro_defined_src(eng, eng->src + ve->guard_off, ve->guard_len))
                                    {
                                        result = next;
                                        done = true;
                                        break;
                                    }
                                    if (wf_hdr_replay_on(eng) && !eng->pp_deferred_macro)
                                    {
                                        uint64_t cpos = 0u;
                                        if (wf_cond_hdr_try_cold(eng, ve->dev, ve->ino, ve->src_start, ve->src_end, ve->path_off, ve->path_len, ve->dir_idx, next, false, &cpos))
                                        {
                                            result = cpos;
                                            done = true;
                                            break;
                                        }
                                        const WfHdrVariant* const rv = wf_hdr_try_match_cold(eng, ve->dev, ve->ino, ve->dir_idx);
                                        if (rv != NULL)
                                        {
                                            eng->hdr_replay_var = rv;
                                            eng->lex_stopped_at_dir = true;
                                            result = next;
                                            done = true;
                                            break;
                                        }
                                        if (wf_cond_hdr_try_cold(eng, ve->dev, ve->ino, ve->src_start, ve->src_end, ve->path_off, ve->path_len, ve->dir_idx, next, true, &cpos))
                                        {
                                            result = cpos;
                                            done = true;
                                            break;
                                        }
                                    }
                                    const uint32_t hc_base = eng->hdr_cache_count;
                                    int32_t cidx = -1;
                                    if (__builtin_expect(eng->hdr_cache_count < BUSTER_WF_MAX_HDR_CACHE, 1))
                                    {
                                        cidx = (int32_t)eng->hdr_cache_count++;
                                        eng->hdr_cache[cidx] = (WfHdrCacheEntry){
                                            .dev = ve->dev,
                                            .ino = ve->ino,
                                            .src_start = ve->src_start,
                                            .src_end = ve->src_end,
                                            .path_off = ve->path_off,
                                            .path_len = ve->path_len,
                                            .req_off = is_angled ? ve->req_off : 0u,
                                            .req_hash = is_angled ? nhash : 0u,
                                            .req_len = is_angled ? ve->req_len : 0u,
                                            .req_angled = is_angled,
                                            .pragma_once = false,
                                            .guard_checked = false,
                                            .vfs_idx = (int16_t)(eidx - 1u),
                                            .dir_idx = ve->dir_idx,
                                            .guard_id = 0u,
                                        };
                                    }
                                    else
                                    {
                                        wf_fail_cold(eng, "header cache capacity exceeded");
                                    }
                                    eng->inc_stack[eng->inc_depth].saved_pos = (uint32_t)next;
                                    eng->inc_depth += 1u;
                                    WfIncFrame* const nf = &eng->inc_stack[eng->inc_depth];
                                    nf->src_start = ve->src_start;
                                    nf->src_end = ve->src_end;
                                    nf->saved_pos = ve->src_start;
                                    nf->line_off = ve->src_start;
                                    nf->line_num = 1;
                                    nf->dir_idx = ve->dir_idx;
                                    nf->file_path_off = ve->path_off;
                                    nf->file_path_len = ve->path_len;
                                    nf->virt_file_off = ve->path_off;
                                    nf->virt_file_len = ve->path_len;
                                    nf->quoted_file_len = 0u;
                                    nf->if_depth_base = eng->pp_if_depth;
                                    nf->hdr_idx = cidx;
                                    eng->cur_src_start = ve->src_start;
                                    eng->cur_src_end = ve->src_end;
                                    if (wf_hdr_replay_on(eng) && eng->inc_depth >= 1u && eng->inc_depth <= BUSTER_WF_HR_REC_STACK &&
                                        !eng->pp_deferred_macro && ve->src_start >= BUSTER_WF_VFS_ARENA_BASE)
                                    {
                                        wf_hdr_rec_start_cold(eng, ve->dev, ve->ino, ve->dir_idx, hc_base);
                                    }
                                    result = (uint64_t)ve->src_start;
                                    done = true;
                                    break;
                                }
                            }
                            vslot = (vslot + 1u) & (BUSTER_WF_VFS_HT_SIZE - 1u);
                        }
                    }
                    if (!done)
                    {
                        char resolved[1024];
                        uint32_t dir_idx = 0u;
                        const int fd = wf_pp_open_include_cold(eng, name, is_angled, is_next, resolved, (uint32_t)sizeof(resolved), &dir_idx);
                        if (fd < 0)
                        {
                            result = next;
                        }
                        else
                        {
                            const uint32_t prev_cnt = eng->hdr_cache_count;
                            const uint32_t prev_depth = eng->inc_depth;
                            const uint64_t rpos = wf_pp_push_fd_cold(eng, fd, resolved, dir_idx, next, !is_next);
                            if (eng->hdr_rec_active && eng->inc_depth > prev_depth && eng->cur_src_start < BUSTER_WF_VFS_ARENA_BASE)
                            {
                                wf_hdr_rec_abort_cold(eng);
                            }
                            if (!is_next && eng->hdr_replay_var != NULL && eng->vfs_count < BUSTER_WF_MAX_VFS_HDRS &&
                                eng->vfs_ht[vslot] == 0u && nlen < 65535u && cdlen < 65535u)
                            {
                                const WfHdrVariant* const rv = eng->hdr_replay_var;
                                for (uint32_t vi = 0u; vi < eng->vfs_count; vi += 1u)
                                {
                                    const WfVfsEntry* const bve = &eng->vfs_entries[vi];
                                    if (bve->dev == rv->dev && bve->ino == rv->ino)
                                    {
                                        const uint32_t vreq_off = wf_vfs_arena_copy_str_cold(eng, (const uint8_t*)name, nlen);
                                        const uint32_t vcd_off = cdlen > 0u ? wf_vfs_arena_copy_str_cold(eng, cdp, cdlen) : 0u;
                                        if (vreq_off != 0u && (cdlen == 0u || vcd_off != 0u))
                                        {
                                            const uint32_t vidx = eng->vfs_count++;
                                            eng->vfs_entries[vidx] = (WfVfsEntry){
                                                .dev = bve->dev,
                                                .ino = bve->ino,
                                                .src_start = bve->src_start,
                                                .src_end = bve->src_end,
                                                .path_off = bve->path_off,
                                                .path_len = bve->path_len,
                                                .req_off = vreq_off,
                                                .req_hash = nhash,
                                                .cur_dir_off = vcd_off,
                                                .cur_dir_hash = cdh,
                                                .dir_idx = dir_idx,
                                                .req_len = (uint16_t)nlen,
                                                .cur_dir_len = (uint16_t)cdlen,
                                                .req_angled = is_angled,
                                                .guard_checked = bve->guard_checked,
                                                .guard_len = bve->guard_len,
                                                .guard_off = bve->guard_off,
                                            };
                                            eng->vfs_ht[vslot] = (uint16_t)(vidx + 1u);
                                        }
                                        break;
                                    }
                                }
                            }
                            else if (!is_next && eng->hdr_cache_count > prev_cnt)
                            {
                                WfHdrCacheEntry* const ce = &eng->hdr_cache[eng->hdr_cache_count - 1u];
                                if (is_angled)
                                {
                                    ce->req_off = wf_src_arena_copy_str_cold(eng, (const uint8_t*)name, nlen);
                                    ce->req_hash = nhash;
                                    ce->req_len = (uint16_t)(nlen < 65535u ? nlen : 65535u);
                                    ce->req_angled = true;
                                }
                                if (ce->src_start >= BUSTER_WF_VFS_ARENA_BASE && ce->path_off >= BUSTER_WF_VFS_ARENA_BASE &&
                                    eng->vfs_count < BUSTER_WF_MAX_VFS_HDRS && eng->vfs_ht[vslot] == 0u &&
                                    nlen < 65535u && cdlen < 65535u)
                                {
                                    const uint32_t vreq_off = wf_vfs_arena_copy_str_cold(eng, (const uint8_t*)name, nlen);
                                    const uint32_t vcd_off = cdlen > 0u ? wf_vfs_arena_copy_str_cold(eng, cdp, cdlen) : 0u;
                                    if (vreq_off != 0u && (cdlen == 0u || vcd_off != 0u))
                                    {
                                        const bool prev_gc = ce->vfs_idx >= 0 ? eng->vfs_entries[ce->vfs_idx].guard_checked : false;
                                        const uint32_t prev_go = prev_gc ? eng->vfs_entries[ce->vfs_idx].guard_off : 0u;
                                        const uint16_t prev_gl = prev_gc ? eng->vfs_entries[ce->vfs_idx].guard_len : 0u;
                                        const uint32_t vidx = eng->vfs_count++;
                                        eng->vfs_entries[vidx] = (WfVfsEntry){
                                            .dev = ce->dev,
                                            .ino = ce->ino,
                                            .src_start = ce->src_start,
                                            .src_end = ce->src_end,
                                            .path_off = ce->path_off,
                                            .path_len = ce->path_len,
                                            .req_off = vreq_off,
                                            .req_hash = nhash,
                                            .cur_dir_off = vcd_off,
                                            .cur_dir_hash = cdh,
                                            .dir_idx = dir_idx,
                                            .req_len = (uint16_t)nlen,
                                            .cur_dir_len = (uint16_t)cdlen,
                                            .req_angled = is_angled,
                                            .guard_checked = prev_gc,
                                            .guard_len = prev_gl,
                                            .guard_off = prev_go,
                                        };
                                        eng->vfs_ht[vslot] = (uint16_t)(vidx + 1u);
                                        if (ce->vfs_idx < 0) ce->vfs_idx = (int16_t)vidx;
                                    }
                                }
                                if (wf_hdr_replay_on(eng) && eng->inc_depth > prev_depth && eng->inc_depth <= BUSTER_WF_HR_REC_STACK &&
                                    !eng->pp_deferred_macro && ce->src_start >= BUSTER_WF_VFS_ARENA_BASE)
                                {
                                    wf_hdr_rec_start_cold(eng, ce->dev, ce->ino, dir_idx, prev_cnt);
                                }
                            }
                            result = rpos;
                        }
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint64_t wf_pp_handle_include_cold(WfEngine* eng, uint64_t q, uint64_t next, bool is_next)
{
    wf_hdr_rec_note_include_cold(eng, q, next, is_next);
    const uint64_t r = wf_pp_handle_include_impl_cold(eng, q, next, is_next);
    wf_hdr_rec_resume_check(eng);
    return r;
}

BUSTER_WF_WARM_FE
static bool wf_pp_pop_include_cold(WfEngine* eng)
{
    bool result;
    if (eng->inc_depth == 0u)
    {
        result = false;
    }
    else
    {
        if (__builtin_expect(eng->cond_active_cidx < BUSTER_WF_CH_MAX &&
                             eng->inc_depth == (uint32_t)eng->cond_active_inc_depth, 0))
        {
            const uint32_t cidx = eng->cond_active_cidx;
            if (eng->hdr_pool != NULL && cidx < eng->hdr_pool->cond_count)
            {
                const WfCondHeader* const ch = &eng->hdr_pool->conds[cidx];
                uint16_t dmask = 0u;
                for (uint32_t di = 0u; di < (uint32_t)ch->du_count; di += 1u)
                {
                    const uint32_t did = ch->du_ids[di];
                    const bool is_def = ((eng->is_defined_bits[did >> 6] >> (did & 63u)) & 1u) != 0u;
                    if (is_def)
                    {
                        dmask |= (uint16_t)(1u << di);
                        const uint32_t mid = (((eng->is_macro_bits[did >> 6] >> (did & 63u)) & 1u) != 0u) ? eng->macro_of_ident[did] : 0u;
                        eng->cond_ran_du_hash[cidx][di] = mid != 0u ? eng->macro_def_hash[mid] : 0u;
                    }
                    else
                    {
                        eng->cond_ran_du_hash[cidx][di] = 0u;
                    }
                }
                eng->cond_ran_du_def_mask[cidx] = dmask;
                eng->cond_ran_mask |= (UINT32_C(1) << cidx);
            }
            eng->cond_active_cidx = 255u;
            eng->cond_active_inc_depth = 0u;
        }
        if (eng->hdr_pool != NULL && eng->hdr_pool->rec_depth > 0u &&
            eng->hdr_pool->rec_stack[eng->hdr_pool->rec_depth - 1u].inc_depth == eng->inc_depth)
        {
            wf_hdr_rec_finish_cold(eng);
        }
        eng->inc_depth -= 1u;
        const WfIncFrame* const fr = &eng->inc_stack[eng->inc_depth];
        eng->cur_src_start = fr->src_start;
        eng->cur_src_end = fr->src_end;
        eng->lex_pos = (uint64_t)fr->saved_pos;
        wf_hdr_rec_resume_check(eng);
        result = true;
    }
    return result;
}

BUSTER_WF_WARM_FE
static void wf_pp_handle_pragma_cold(WfEngine* eng, uint64_t q, uint64_t next)
{
    const uint8_t* const src = eng->src;
    uint64_t p = wf_pp_skip_ws(src, q, next);
    const uint64_t kw_s = p;
    while (p < next && wf_pp_is_ident_cont(src[p])) p += 1u;
    const uint32_t kw_len = (uint32_t)(p - kw_s);

    if (kw_len == 4u && memcmp(src + kw_s, "once", 4u) == 0)
    {
        const int32_t hidx = eng->inc_stack[eng->inc_depth].hdr_idx;
        if (hidx >= 0 && (uint32_t)hidx < eng->hdr_cache_count)
        {
            eng->hdr_cache[hidx].pragma_once = true;
        }
    }
    else
    {
        if ((kw_len == 10u && memcmp(src + kw_s, "push_macro", 10u) == 0) ||
            (kw_len == 9u && memcmp(src + kw_s, "pop_macro", 9u) == 0))
        {
            if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_abort_cold(eng);
            const bool is_push = (kw_len == 10u);
            while (p < next && src[p] != '"') p += 1u;
            if (p < next)
            {
                p += 1u;
                const uint64_t ns = p;
                while (p < next && src[p] != '"' && src[p] != '\n') p += 1u;
                const uint32_t nlen = (uint32_t)(p - ns);
                if (nlen != 0u)
                {
                    const uint32_t id = wf_pp_intern_raw(eng, src + ns, nlen);
                    if (!(id == 0u || id >= BUSTER_WF_MAX_IDENTS))
                    {
                        if (is_push)
                        {
                            if (__builtin_expect(eng->pp_macro_sp < BUSTER_WF_MAX_PUSH_MACROS, 1))
                            {
                                WfMacroSaved sv;
                                memset(&sv, 0, sizeof(sv));
                                sv.ident_id = id;
                                sv.was_defined = wf_pp_id_is_defined(eng, id);
                                const uint32_t mid = eng->macro_of_ident[id];
                                if (sv.was_defined && mid != 0u) sv.saved = eng->macros[mid];
                                eng->pp_macro_stack[eng->pp_macro_sp++] = sv;
                            }
                            else
                            {
                                wf_fail_cold(eng, "pragma push_macro stack overflow");
                            }
                        }
                        else
                        {
                            for (int32_t i = (int32_t)eng->pp_macro_sp - 1; i >= 0; i -= 1)
                            {
                                if (eng->pp_macro_stack[i].ident_id == id)
                                {
                                    const WfMacroSaved sv = eng->pp_macro_stack[i];
                                    for (uint32_t j = (uint32_t)i; j + 1u < eng->pp_macro_sp; j += 1u)
                                    {
                                        eng->pp_macro_stack[j] = eng->pp_macro_stack[j + 1u];
                                    }
                                    eng->pp_macro_sp -= 1u;
                                    if (sv.was_defined) wf_pp_install_macro_struct(eng, id, &sv.saved, false);
                                    else wf_pp_undef_id(eng, id);
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }
        else
        {
            if (kw_len == 4u && memcmp(src + kw_s, "pack", 4u) == 0)
            {
                if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_abort_cold(eng);
                p = wf_pp_skip_ws(src, p, next);
                if (!(p >= next || src[p] != '('))
                {
                    p += 1u;
                    uint64_t end_p = p;
                    while (end_p < next && src[end_p] != ')' && src[end_p] != '\n') end_p += 1u;
                    WfPpTok raw[16];
                    WfPpTok exp[16];
                    const uint32_t nr = wf_pp_lex_buffer_cold(eng, src + p, (uint32_t)(end_p - p), (uint32_t)p, false, raw, 16u);
                    const uint32_t ne = wf_pp_expand_stream_cold(eng, raw, nr, exp, 16u, false, NULL);
                    uint32_t op = 0u;
                    uint32_t val = 0u;
                    if (ne > 0u)
                    {
                        uint32_t idx = 0u;
                        if (exp[0].kind == WF_TOK_IDENT && exp[0].data < BUSTER_WF_MAX_IDENTS)
                        {
                            const uint32_t sl = eng->ident_str_len[exp[0].data];
                            const uint8_t* const sp = eng->str_pool + eng->ident_str_off[exp[0].data];
                            if (sl == 4u && memcmp(sp, "push", 4u) == 0)
                            {
                                op = 1u;
                                val = 0xffffu;
                                idx = 1u;
                            }
                            else if (sl == 3u && memcmp(sp, "pop", 3u) == 0)
                            {
                                op = 2u;
                                val = 0xffffu;
                                idx = 1u;
                            }
                        }
                        for (; idx < ne; idx += 1u)
                        {
                            if (exp[idx].kind == WF_TOK_INT)
                            {
                                val = exp[idx].data & 0xffffu;
                                break;
                            }
                        }
                    }
                    if (__builtin_expect(eng->tile != NULL && eng->tile->count < BUSTER_WF_TILE_MAX, 1))
                    {
                        const uint32_t ti = eng->tile->count++;
                        eng->tile->kind[ti] = WF_TOK_PRAGMA_PACK;
                        eng->tile->tok_len[ti] = 0u;
                        eng->tile->data[ti] = (op << 16) | (val & 0xffffu);
                    }
                    else if (eng->tile != NULL)
                    {
                        wf_fail_cold(eng, "tile token capacity exceeded at pragma pack");
                    }
                }
            }
        }
    }
}

BUSTER_WF_WARM_FE
static void wf_pp_handle_line_cold(WfEngine* eng, uint64_t q, uint64_t next)
{
    if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_abort_cold(eng);
    uint8_t sbuf[1024 + 64];
    const uint32_t sl = wf_pp_copy_spliced_cold(eng->src, q, next, sbuf, 1024u);
    WfPpTok raw[64];
    WfPpTok exp[64];
    const uint32_t nr = wf_pp_lex_buffer_cold(eng, sbuf, sl, (uint32_t)q, false, raw, 64u);
    const uint32_t ne = wf_pp_expand_stream_cold(eng, raw, nr, exp, 64u, false, NULL);
    if (ne != 0u)
    {
        WfIncFrame* const fr = &eng->inc_stack[eng->inc_depth];
        if (exp[0].kind == WF_TOK_INT)
        {
            fr->line_off = (uint32_t)next;
            fr->line_num = (int32_t)exp[0].data;
        }
        else if (exp[0].kind == WF_TOK_INT64 && exp[0].data < eng->i64_count)
        {
            fr->line_off = (uint32_t)next;
            fr->line_num = (int32_t)eng->i64_pool[exp[0].data];
        }
        if (ne >= 2u && exp[1].kind == WF_TOK_STR)
        {
            const uint32_t soff = exp[1].data;
            const uint64_t send = wf_scan_string(eng->src, soff, eng->src_arena_cap);
            if (send >= soff + 2u)
            {
                fr->virt_file_off = soff + 1u;
                fr->virt_file_len = (uint32_t)(send - soff - 2u);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 8. Full C17 #if / #elif 64-bit Signed/Unsigned Constant Expression Evaluator
// ---------------------------------------------------------------------------

BUSTER_WF_WARM_FE
static int64_t wf_pp_eval_has_query_cold(WfEngine* eng, uint32_t qid, const WfPpTok* toks, uint32_t start, uint32_t end)
{
    int64_t result;
    bool done = false;
    if (start >= end)
    {
        result = 0;
    }
    else
    {
        if (qid == eng->has_include_id || qid == eng->has_include_next_id)
        {
            const bool is_next = (qid == eng->has_include_next_id);
            if (__builtin_expect(eng->hdr_rec_active && is_next && eng->hdr_rec != NULL, 0))
            {
                eng->hdr_rec->used_inc_next = true;
            }
            char name[512];
            bool is_angled = false;
            if (toks[start].kind == WF_TOK_STR)
            {
                const uint32_t soff = toks[start].data;
                const uint64_t send = wf_scan_string(eng->src, soff, eng->src_arena_cap);
                const uint32_t inner = send > soff + 2u ? (uint32_t)(send - soff - 2u) : 0u;
                const uint32_t cp = inner + 1u < sizeof(name) ? inner : (uint32_t)sizeof(name) - 1u;
                memcpy(name, eng->src + soff + 1u, cp);
                name[cp] = '\0';
            }
            else if (toks[start].kind == WF_TOK_LT)
            {
                is_angled = true;
                uint32_t w = 0u;
                for (uint32_t i = start + 1u; i < end && toks[i].kind != WF_TOK_GT && w + 16u < sizeof(name); i += 1u)
                {
                    w += wf_pp_spell_tok_cold(eng, &toks[i], (uint8_t*)(name + w), (uint32_t)sizeof(name) - 1u - w);
                }
                name[w] = '\0';
            }
            else
            {
                result = 0;
                done = true;
            }
            if (!done)
            {
                char resolved[1024];
                result = wf_pp_resolve_include_cold(eng, name, is_angled, is_next, resolved, (uint32_t)sizeof(resolved), NULL) ? 1 : 0;
            }
        }
        else
        {
            uint8_t sbuf[128];
            const uint32_t sl = wf_pp_spell_tok_cold(eng, &toks[start], sbuf, (uint32_t)sizeof(sbuf) - 1u);
            sbuf[sl] = '\0';
            const char* s = (const char*)sbuf;

            if (qid == eng->has_builtin_id)
            {
                result = (strcmp(s, "__builtin_expect") == 0 || strcmp(s, "__builtin_offsetof") == 0 ||
                          strcmp(s, "__builtin_clz") == 0 || strcmp(s, "__builtin_clzll") == 0 ||
                          strcmp(s, "__builtin_ctz") == 0 || strcmp(s, "__builtin_ctzll") == 0 ||
                          strcmp(s, "__builtin_bswap16") == 0 || strcmp(s, "__builtin_bswap32") == 0 ||
                          strcmp(s, "__builtin_bswap64") == 0 || strcmp(s, "__builtin_inff") == 0 ||
                          strcmp(s, "__builtin_inf") == 0 || strcmp(s, "__builtin_nanf") == 0 ||
                          strcmp(s, "__builtin_huge_val") == 0 || strcmp(s, "__builtin_floor") == 0 ||
                          strcmp(s, "__builtin_ceil") == 0 || strcmp(s, "__sync_synchronize") == 0)
                             ? 1
                             : 0;
            }
            else
            {
                if (qid == eng->has_attribute_id)
                {
                    result = (strcmp(s, "aligned") == 0 || strcmp(s, "__aligned__") == 0 ||
                              strcmp(s, "packed") == 0 || strcmp(s, "__packed__") == 0 ||
                              strcmp(s, "unused") == 0 || strcmp(s, "__unused__") == 0 ||
                              strcmp(s, "noreturn") == 0 || strcmp(s, "__noreturn__") == 0 ||
                              strcmp(s, "always_inline") == 0 || strcmp(s, "__always_inline__") == 0 ||
                              strcmp(s, "noinline") == 0 || strcmp(s, "__noinline__") == 0 ||
                              strcmp(s, "deprecated") == 0 || strcmp(s, "format") == 0 ||
                              strcmp(s, "visibility") == 0 || strcmp(s, "weak") == 0 ||
                              strcmp(s, "nonnull") == 0 || strcmp(s, "__nonnull__") == 0 ||
                              strcmp(s, "malloc") == 0 || strcmp(s, "__malloc__") == 0 ||
                              strcmp(s, "pure") == 0 || strcmp(s, "__pure__") == 0 ||
                              strcmp(s, "const") == 0 || strcmp(s, "__const__") == 0 ||
                              strcmp(s, "warn_unused_result") == 0 || strcmp(s, "__warn_unused_result__") == 0 ||
                              strcmp(s, "returns_nonnull") == 0 || strcmp(s, "__returns_nonnull__") == 0 ||
                              strcmp(s, "nothrow") == 0 || strcmp(s, "__nothrow__") == 0 ||
                              strcmp(s, "leaf") == 0 || strcmp(s, "__leaf__") == 0 ||
                              strcmp(s, "cold") == 0 || strcmp(s, "hot") == 0 ||
                              strcmp(s, "fallthrough") == 0 || strcmp(s, "transparent_union") == 0)
                                 ? 1
                                 : 0;
                }
                else
                {
                    if (qid == eng->has_feature_id || qid == eng->has_extension_id)
                    {
                        result = (strcmp(s, "c_static_assert") == 0 || strcmp(s, "c_generic_selections") == 0 ||
                                  strcmp(s, "c_alignas") == 0 || strcmp(s, "c_alignof") == 0)
                                     ? 1
                                     : 0;
                    }
                    else
                    {
                        result = 0;
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static uint32_t wf_pp_rewrite_if_queries_cold(WfEngine* eng, const WfPpTok* in, uint32_t nin, WfPpTok* out, uint32_t cap)
{
    uint32_t w = 0u;
    uint32_t i = 0u;
    while (i < nin && w < cap)
    {
        const uint8_t k = in[i].kind;
        const uint32_t d = in[i].data;
        if ((k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT) && d == eng->defined_ident_id)
        {
            uint32_t q = i + 1u;
            bool parens = false;
            if (q < nin && in[q].kind == WF_TOK_LPAREN) { parens = true; q += 1u; }
            int64_t val = 0;
            if (q < nin && (in[q].kind == WF_TOK_IDENT || in[q].kind == WF_TOK_MACRO_IDENT ||
                            (in[q].kind >= WF_TOK_KW_FIRST && in[q].kind <= WF_TOK_KW_LAST)))
            {
                val = wf_pp_id_is_defined(eng, in[q].data) ? 1 : 0;
                if (__builtin_expect(eng->hdr_rec_active, 0))
                {
                    wf_hdr_rec_dep_id_cold(eng, in[q].data, val != 0 ? 2u : 0u, 0u);
                }
                q += 1u;
            }
            if (parens && q < nin && in[q].kind == WF_TOK_RPAREN) q += 1u;
            WfPpTok nt = { .kind = WF_TOK_INT, .len = 1u, .flags = 0u, .hs_len = 0u, .data = (uint32_t)val, .src_off = in[i].src_off, .hs_off = 0u };
            out[w++] = nt;
            i = q;
            continue;
        }
        if ((k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT) &&
            (d == eng->has_builtin_id || d == eng->has_attribute_id ||
             d == eng->has_feature_id || d == eng->has_extension_id ||
             d == eng->has_include_id || d == eng->has_include_next_id) &&
            i + 1u < nin && in[i + 1u].kind == WF_TOK_LPAREN)
        {
            uint32_t q = i + 2u;
            uint32_t dp = 1u;
            const uint32_t as = q;
            while (q < nin && dp > 0u)
            {
                if (in[q].kind == WF_TOK_LPAREN) dp += 1u;
                else if (in[q].kind == WF_TOK_RPAREN) { dp -= 1u; if (dp == 0u) break; }
                q += 1u;
            }
            const int64_t val = wf_pp_eval_has_query_cold(eng, d, in, as, q);
            if (q < nin && in[q].kind == WF_TOK_RPAREN) q += 1u;
            WfPpTok nt = { .kind = WF_TOK_INT, .len = 1u, .flags = 0u, .hs_len = 0u, .data = (uint32_t)val, .src_off = in[i].src_off, .hs_off = 0u };
            out[w++] = nt;
            i = q;
            continue;
        }
        out[w++] = in[i++];
    }
    return w;
}

typedef struct WfPpVal WfPpVal;
struct WfPpVal
{
    int64_t v;
    bool uns;
};

static inline void wf_pp_eval_apply_cold(WfPpVal* vs, uint32_t* vsp_io, uint8_t op)
{
    uint32_t vsp = *vsp_io;
    if (op >= 20u && op <= 23u)
    {
        if (vsp >= 1u)
        {
            WfPpVal a = vs[vsp - 1u];
            if (op == 20u) { a.v = (a.v == 0) ? 1 : 0; a.uns = false; }
            else if (op == 21u) a.v = ~a.v;
            else if (op == 22u) a.v = (int64_t)(-(uint64_t)a.v);
            vs[vsp - 1u] = a;
        }
    }
    else
    {
        if (op == 18u || op == 24u)
        {
            // Ternary `cond ? t : f` -> 3 values on stack!
            if (vsp >= 3u)
            {
                const WfPpVal cond = vs[vsp - 3u];
                const WfPpVal tv = vs[vsp - 2u];
                const WfPpVal fv = vs[vsp - 1u];
                WfPpVal r = (cond.v != 0) ? tv : fv;
                r.uns = tv.uns || fv.uns;
                vs[vsp - 3u] = r;
                *vsp_io = vsp - 2u;
            }
        }
        else
        {
            if (vsp >= 2u)
            {
                const WfPpVal b = vs[vsp - 1u];
                const WfPpVal a = vs[vsp - 2u];
                const bool u = a.uns || b.uns;
                WfPpVal r = { .v = 0, .uns = u };
                switch (op)
                {
                    case 1u:  r.v = (a.v != 0 || b.v != 0) ? 1 : 0; r.uns = false; break;
                    case 2u:  r.v = (a.v != 0 && b.v != 0) ? 1 : 0; r.uns = false; break;
                    case 3u:  r.v = a.v | b.v; break;
                    case 4u:  r.v = a.v ^ b.v; break;
                    case 5u:  r.v = a.v & b.v; break;
                    case 6u:  r.v = (a.v == b.v) ? 1 : 0; r.uns = false; break;
                    case 7u:  r.v = (a.v != b.v) ? 1 : 0; r.uns = false; break;
                    case 8u:  r.v = (u ? ((uint64_t)a.v < (uint64_t)b.v) : (a.v < b.v)) ? 1 : 0; r.uns = false; break;
                    case 9u:  r.v = (u ? ((uint64_t)a.v <= (uint64_t)b.v) : (a.v <= b.v)) ? 1 : 0; r.uns = false; break;
                    case 10u: r.v = (u ? ((uint64_t)a.v > (uint64_t)b.v) : (a.v > b.v)) ? 1 : 0; r.uns = false; break;
                    case 11u: r.v = (u ? ((uint64_t)a.v >= (uint64_t)b.v) : (a.v >= b.v)) ? 1 : 0; r.uns = false; break;
                    case 12u: r.v = (int64_t)((uint64_t)a.v << ((uint32_t)b.v & 63u)); r.uns = a.uns; break;
                    case 13u: r.v = a.uns ? (int64_t)((uint64_t)a.v >> ((uint32_t)b.v & 63u)) : (a.v >> ((uint32_t)b.v & 63u)); r.uns = a.uns; break;
                    case 14u: r.v = (int64_t)((uint64_t)a.v + (uint64_t)b.v); break;
                    case 15u: r.v = (int64_t)((uint64_t)a.v - (uint64_t)b.v); break;
                    case 16u: r.v = (int64_t)((uint64_t)a.v * (uint64_t)b.v); break;
                    case 17u:
                        if (b.v == 0) r.v = 0;
                        else if (u) r.v = (int64_t)((uint64_t)a.v / (uint64_t)b.v);
                        else if (a.v == INT64_MIN && b.v == -1) r.v = INT64_MIN;
                        else r.v = a.v / b.v;
                        break;
                    case 19u:
                        if (b.v == 0) r.v = 0;
                        else if (u) r.v = (int64_t)((uint64_t)a.v % (uint64_t)b.v);
                        else if (a.v == INT64_MIN && b.v == -1) r.v = 0;
                        else r.v = a.v % b.v;
                        break;
                    default: break;
                }
                vs[vsp - 2u] = r;
                *vsp_io = vsp - 1u;
            }
        }
    }
}

BUSTER_WF_WARM_FE
static int64_t wf_pp_eval_if_cold(WfEngine* eng, uint64_t p, uint64_t end)
{
    uint8_t sbuf[4096 + 64];
    const uint64_t raw_len = end > p ? (end - p) : 0u;
    const uint8_t* sptr = eng->src + p;
    uint32_t sl = (uint32_t)raw_len;
    if (raw_len > 0u && wf_pp_has_backslash_avx512(sptr, (uint32_t)raw_len))
    {
        sl = wf_pp_copy_spliced_cold(eng->src, p, end, sbuf, 4096u);
        sptr = sbuf;
    }
    WfPpTok raw[512];
    WfPpTok pre[512];
    WfPpTok exp[512];
    WfPpTok fin_buf[512];

    const uint32_t nr = wf_pp_lex_buffer_cold(eng, sptr, sl, (uint32_t)p, false, raw, 512u);
    bool has_q = false;
    bool has_m = false;
    for (uint32_t i = 0u; i < nr; i += 1u)
    {
        const uint8_t k = raw[i].kind;
        if (k == WF_TOK_MACRO_IDENT) has_m = true;
        if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT)
        {
            const uint32_t d = raw[i].data;
            if (d == eng->defined_ident_id || d == eng->has_builtin_id || d == eng->has_attribute_id ||
                d == eng->has_feature_id || d == eng->has_extension_id ||
                d == eng->has_include_id || d == eng->has_include_next_id)
            {
                has_q = true;
            }
        }
    }
    const WfPpTok* pre_ptr = raw;
    uint32_t np = nr;
    if (has_q)
    {
        np = wf_pp_rewrite_if_queries_cold(eng, raw, nr, pre, 512u);
        pre_ptr = pre;
        has_m = false;
        for (uint32_t i = 0u; i < np; i += 1u)
        {
            if (pre[i].kind == WF_TOK_MACRO_IDENT) { has_m = true; break; }
        }
    }
    if (__builtin_expect(eng->hdr_rec_active, 0))
    {
        for (uint32_t i = 0u; i < np; i += 1u)
        {
            const uint8_t k = pre_ptr[i].kind;
            if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST))
            {
                const uint32_t d = pre_ptr[i].data;
                const bool is_mac = d < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[d >> 6] >> (d & 63u)) & 1u) != 0u);
                const uint32_t mid = is_mac ? eng->macro_of_ident[d] : 0u;
                if (mid != 0u) wf_hdr_rec_use_macro_cold(eng, mid);
                else wf_hdr_rec_dep_id_cold(eng, d, 0u, 0u);
            }
        }
    }
    const WfPpTok* fin = pre_ptr;
    uint32_t nf = np;
    if (has_m)
    {
        const uint32_t ne = wf_pp_expand_stream_cold(eng, pre_ptr, np, exp, 512u, false, NULL);
        nf = wf_pp_rewrite_if_queries_cold(eng, exp, ne, fin_buf, 512u);
        fin = fin_buf;
        if (__builtin_expect(eng->hdr_rec_active, 0))
        {
            for (uint32_t i = 0u; i < nf; i += 1u)
            {
                const uint8_t k = fin[i].kind;
                if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST))
                {
                    const uint32_t d = fin[i].data;
                    const bool is_mac = d < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[d >> 6] >> (d & 63u)) & 1u) != 0u);
                    const uint32_t mid = is_mac ? eng->macro_of_ident[d] : 0u;
                    if (mid != 0u) wf_hdr_rec_use_macro_cold(eng, mid);
                    else wf_hdr_rec_dep_id_cold(eng, d, 0u, 0u);
                }
            }
        }
    }

    WfPpVal vs[64];
    uint16_t ops[64];
    uint32_t vsp = 0u;
    uint32_t osp = 0u;
    bool want_val = true;

    for (uint32_t i = 0u; i < nf; i += 1u)
    {
        const uint8_t k = fin[i].kind;
        if (want_val)
        {
            if (k == WF_TOK_LPAREN)
            {
                if (osp < 64u) ops[osp++] = 0u; // lparen prec=0
                continue;
            }
            if (k == WF_TOK_LNOT || k == WF_TOK_BITNOT || k == WF_TOK_MINUS || k == WF_TOK_PLUS)
            {
                const uint8_t uop = k == WF_TOK_LNOT ? 20u : (k == WF_TOK_BITNOT ? 21u : (k == WF_TOK_MINUS ? 22u : 23u));
                if (osp < 64u) ops[osp++] = (uint16_t)((13u << 8) | uop);
                continue;
            }
            WfPpVal v = { .v = 0, .uns = false };
            if (k == WF_TOK_INT)
            {
                v.v = (int64_t)(uint64_t)fin[i].data;
            }
            else if (k == WF_TOK_INT64 && fin[i].data < eng->i64_count)
            {
                v.v = (int64_t)eng->i64_pool[fin[i].data];
                v.uns = (eng->i64_type[fin[i].data] & BUSTER_WF_TY_UNSIGNED) != 0u;
            }
            // Any remaining identifier (undefined macro) evaluates to 0 per C17 6.10.1!
            if (vsp < 64u) vs[vsp++] = v;
            want_val = false;
            continue;
        }

        if (k == WF_TOK_RPAREN)
        {
            while (osp > 0u && ops[osp - 1u] != 0u)
            {
                wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)(ops[--osp] & 0xffu));
            }
            if (osp > 0u) osp -= 1u;
            continue;
        }
        if (k == WF_TOK_QUESTION)
        {
            while (osp > 0u && (ops[osp - 1u] >> 8) > 2u)
            {
                wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)(ops[--osp] & 0xffu));
            }
            if (osp < 64u) ops[osp++] = (uint16_t)((2u << 8) | 18u); // ternary '?' marker
            want_val = true;
            continue;
        }
        if (k == WF_TOK_COLON)
        {
            while (osp > 0u && ((ops[osp - 1u] >> 8) > 2u || (ops[osp - 1u] & 0xffu) == 24u))
            {
                wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)(ops[--osp] & 0xffu));
            }
            if (osp > 0u && (ops[osp - 1u] & 0xffu) == 18u)
            {
                ops[osp - 1u] = (uint16_t)((2u << 8) | 24u);
            }
            want_val = true;
            continue;
        }
        if (k == WF_TOK_COMMA)
        {
            while (osp > 0u && (ops[osp - 1u] >> 8) >= 1u)
            {
                wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)(ops[--osp] & 0xffu));
            }
            if (vsp > 0u) vsp -= 1u;
            want_val = true;
            continue;
        }

        uint8_t bop = 0u;
        uint8_t prec = 0u;
        switch (k)
        {
            case WF_TOK_LOR:     bop = 1u;  prec = 3u;  break;
            case WF_TOK_LAND:    bop = 2u;  prec = 4u;  break;
            case WF_TOK_BITOR:   bop = 3u;  prec = 5u;  break;
            case WF_TOK_BITXOR:  bop = 4u;  prec = 6u;  break;
            case WF_TOK_AMP:     bop = 5u;  prec = 7u;  break;
            case WF_TOK_EQ:      bop = 6u;  prec = 8u;  break;
            case WF_TOK_NE:      bop = 7u;  prec = 8u;  break;
            case WF_TOK_LT:      bop = 8u;  prec = 9u;  break;
            case WF_TOK_LE:      bop = 9u;  prec = 9u;  break;
            case WF_TOK_GT:      bop = 10u; prec = 9u;  break;
            case WF_TOK_GE:      bop = 11u; prec = 9u;  break;
            case WF_TOK_SHL:     bop = 12u; prec = 10u; break;
            case WF_TOK_SHR:     bop = 13u; prec = 10u; break;
            case WF_TOK_PLUS:    bop = 14u; prec = 11u; break;
            case WF_TOK_MINUS:   bop = 15u; prec = 11u; break;
            case WF_TOK_STAR:    bop = 16u; prec = 12u; break;
            case WF_TOK_SLASH:   bop = 17u; prec = 12u; break;
            case WF_TOK_PERCENT: bop = 19u; prec = 12u; break;
            default: break;
        }
        if (bop == 0u) break;
        while (osp > 0u && (ops[osp - 1u] >> 8) >= prec)
        {
            wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)(ops[--osp] & 0xffu));
        }
        if (osp < 64u) ops[osp++] = (uint16_t)((prec << 8) | bop);
        want_val = true;
    }

    while (osp > 0u)
    {
        const uint8_t op = (uint8_t)(ops[--osp] & 0xffu);
        if (op != 0u) wf_pp_eval_apply_cold(vs, &vsp, op);
    }
    return vsp > 0u ? vs[0].v : 0;
}

// ---------------------------------------------------------------------------
// #if/#elif evaluation without the general machinery (#4961, lever L-dir).
// The line becomes tokens in one pass (comments and splices skipped); macros whose bodies are integer expressions
// are expanded (object-like and function-like, with `##` between names), and the result is evaluated with
// wf_pp_eval_apply_cold's arithmetic. What it cannot take returns false for wf_pp_eval_if_cold: `__has_*` queries,
// character and string literals, `U` suffixes and values past INT64_MAX, `#`, variadic, empty and dynamic macros,
// a function-like name that ends an expansion, the comma operator. Dependencies are recorded as before: a name
// written in the line as wf_is_macro_defined and the old line evaluator recorded it, a macro's own tokens as
// wf_pp_eval_if_cold does.
// ---------------------------------------------------------------------------

#define BUSTER_WF_IFX_MAX_TOKS 128u
#define BUSTER_WF_IFX_MAX_DEPTH 16u
#define BUSTER_WF_IFX_POOL 1024u

enum
{
    WF_IFX_NUM = 1,
    WF_IFX_ID = 2,
    WF_IFX_OP = 3,
    WF_IFX_PARAM = 4,
    WF_IFX_PASTE = 5,
};

// Where an identifier's spelling lives (WfIfxTok.tok of a WF_IFX_ID).
enum
{
    WF_IFX_SP_TABLE = 0, // the identifier table: id
    WF_IFX_SP_LINE = 1,  // the line, at u.s.off
    WF_IFX_SP_PASTE = 2, // the paste buffer, at u.s.off
};

typedef struct WfIfxTok WfIfxTok;
struct WfIfxTok
{
    uint8_t kind;
    uint8_t tok;     // WF_IFX_OP: the WF_TOK_* punctuator; WF_IFX_ID: WF_IFX_SP_*
    uint8_t uns;     // WF_IFX_NUM: unsigned; WF_IFX_PARAM: the PP flags
    uint8_t pad;
    uint32_t id;     // WF_IFX_ID from the table: identifier id; WF_IFX_PARAM: parameter index
    union
    {
        int64_t val; // WF_IFX_NUM
        struct
        {
            uint32_t off;
            uint32_t len;
        } s;         // WF_IFX_ID from the line or the paste buffer
    } u;
};

typedef struct WfIfx WfIfx;
struct WfIfx
{
    WfEngine* eng;
    const uint8_t* line;
    uint32_t hide[BUSTER_WF_IFX_MAX_DEPTH];
    uint32_t nhide;
    uint32_t pbuf_used;
    uint32_t pool_used;
    uint8_t pbuf[512];
    WfIfxTok pool[BUSTER_WF_IFX_POOL];
};

// Takes count tokens from the pool (NULL when it is full); wf_ifx_give returns them.
static inline WfIfxTok* wf_ifx_take(WfIfx* x, uint32_t count)
{
    WfIfxTok* r = NULL;
    if (x->pool_used + count <= BUSTER_WF_IFX_POOL)
    {
        r = x->pool + x->pool_used;
        x->pool_used += count;
    }
    return r;
}

static inline void wf_ifx_give(WfIfx* x, uint32_t count)
{
    x->pool_used -= count;
}

static inline const uint8_t* wf_ifx_spelling(const WfIfx* x, const WfIfxTok* t)
{
    const uint8_t* p = x->line + t->u.s.off;
    if (t->tok == WF_IFX_SP_TABLE) p = x->eng->str_pool + x->eng->ident_str_off[t->id];
    else if (t->tok == WF_IFX_SP_PASTE) p = x->pbuf + t->u.s.off;
    return p;
}

static inline uint32_t wf_ifx_spelling_len(const WfIfx* x, const WfIfxTok* t)
{
    return t->tok == WF_IFX_SP_TABLE ? (uint32_t)x->eng->ident_str_len[t->id] : t->u.s.len;
}

static inline WfIfxTok wf_ifx_num(int64_t v, bool uns)
{
    WfIfxTok t;
    t.kind = WF_IFX_NUM;
    t.tok = 0u;
    t.uns = uns ? 1u : 0u;
    t.pad = 0u;
    t.id = 0u;
    t.u.val = v;
    return t;
}

// A macro body token (or a SINGLE macro's token) as an evaluator token. False to refuse.
static bool wf_ifx_from_pp(const WfEngine* eng, uint8_t k, uint8_t fl, uint32_t d, WfIfxTok* o)
{
    bool ok = true;
    *o = wf_ifx_num(0, false);
    if (k == WF_TOK_INT)
    {
        o->u.val = (int64_t)(uint64_t)d;
    }
    else if (k == WF_TOK_INT64)
    {
        ok = d < eng->i64_count;
        if (ok)
        {
            o->u.val = (int64_t)eng->i64_pool[d];
            o->uns = (eng->i64_type[d] & BUSTER_WF_TY_UNSIGNED) != 0u ? 1u : 0u;
        }
    }
    else if (k == WF_TOK_IDENT || k == WF_TOK_MACRO_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST))
    {
        o->kind = WF_IFX_ID;
        o->tok = WF_IFX_SP_TABLE;
        o->id = d;
        ok = d != 0u && d < BUSTER_WF_MAX_IDENTS;
    }
    else if (k == WF_TOK_PP_PARAM)
    {
        o->kind = WF_IFX_PARAM;
        o->id = d;
        o->uns = fl;
        ok = (fl & BUSTER_WF_PP_PARAM_STR) == 0u;
    }
    else if (k == WF_TOK_PP_PASTE)
    {
        o->kind = WF_IFX_PASTE;
    }
    else if ((k >= WF_TOK_LOR && k <= WF_TOK_LNOT) || k == WF_TOK_LPAREN || k == WF_TOK_RPAREN || k == WF_TOK_COMMA ||
             k == WF_TOK_COLON || k == WF_TOK_QUESTION || k == WF_TOK_BITNOT)
    {
        o->kind = WF_IFX_OP;
        o->tok = k;
    }
    else
    {
        ok = false;
    }
    return ok;
}

static bool wf_ifx_hidden(const WfIfx* x, uint32_t mid)
{
    bool h = false;
    for (uint32_t i = 0u; i < x->nhide; i += 1u) h = h || x->hide[i] == mid;
    return h;
}

static inline bool wf_ifx_push(WfIfxTok* out, uint32_t* n, const WfIfxTok* t)
{
    const bool ok = *n < BUSTER_WF_IFX_MAX_TOKS;
    if (ok) out[(*n)++] = *t;
    return ok;
}

static bool wf_ifx_expand(WfIfx* x, const WfIfxTok* toks, uint32_t n, WfIfxTok* out, uint32_t* nout, bool keep_fn_names, uint32_t depth);

// `defined` at toks[i]: writes 0 or 1 and the index after its operand. False to refuse.
static bool wf_ifx_defined(WfIfx* x, const WfIfxTok* toks, uint32_t n, uint32_t i, int64_t* val, uint32_t* next)
{
    WfEngine* const eng = x->eng;
    uint32_t j = i + 1u;
    const bool parens = j < n && toks[j].kind == WF_IFX_OP && toks[j].tok == WF_TOK_LPAREN;
    if (parens) j += 1u;
    bool ok = j < n && toks[j].kind == WF_IFX_ID;
    if (ok)
    {
        const WfIfxTok* const t = &toks[j];
        if (t->tok == WF_IFX_SP_TABLE)
        {
            const bool d = wf_pp_id_is_defined(eng, t->id);
            if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_dep_id_cold(eng, t->id, d ? 2u : 0u, 0u);
            *val = d ? 1 : 0;
        }
        else
        {
            *val = wf_is_macro_defined(eng, wf_ifx_spelling(x, t), t->u.s.len) ? 1 : 0;
        }
        j += 1u;
        if (parens)
        {
            ok = j < n && toks[j].kind == WF_IFX_OP && toks[j].tok == WF_TOK_RPAREN;
            j += 1u;
        }
    }
    *next = j;
    return ok;
}

// Joins the identifiers `a ## b` into one name in the paste buffer. False to refuse.
static bool wf_ifx_paste(WfIfx* x, const WfIfxTok* a, const WfIfxTok* b, WfIfxTok* o)
{
    bool ok = a->kind == WF_IFX_ID && b->kind == WF_IFX_ID;
    if (ok)
    {
        const uint8_t* const pa = wf_ifx_spelling(x, a);
        const uint32_t la = wf_ifx_spelling_len(x, a);
        const uint8_t* const pb = wf_ifx_spelling(x, b);
        const uint32_t lb = wf_ifx_spelling_len(x, b);
        ok = x->pbuf_used + la + lb <= (uint32_t)sizeof(x->pbuf);
        if (ok)
        {
            const uint32_t off = x->pbuf_used;
            memcpy(x->pbuf + off, pa, la);
            memcpy(x->pbuf + off + la, pb, lb);
            x->pbuf_used = off + la + lb;
            o->kind = WF_IFX_ID;
            o->tok = WF_IFX_SP_PASTE;
            o->uns = 0u;
            o->pad = 0u;
            o->id = 0u;
            o->u.s.off = off;
            o->u.s.len = la + lb;
        }
    }
    return ok;
}

// A function-like invocation of macro mid at toks[i] ('(' at i + 1): substitutes and rescans into out. *next is
// the index after ')'. False to refuse.
static bool wf_ifx_invoke(WfIfx* x, uint32_t mid, const WfIfxTok* toks, uint32_t n, uint32_t i, WfIfxTok* out,
                          uint32_t* nout, uint32_t depth, uint32_t* next)
{
    WfEngine* const eng = x->eng;
    const WfMacro* const m = &eng->macros[mid];
    uint32_t as[16];
    uint32_t ae[16];
    uint32_t na = 0u;
    uint32_t j = i + 2u;
    uint32_t pd = 0u;
    uint32_t start = j;
    bool closed = false;
    bool ok = (m->flags & (BUSTER_WF_MAC_VARIADIC | BUSTER_WF_MAC_GNU_VA)) == 0u && m->param_count <= 16u;
    while (ok && j < n && !closed)
    {
        const WfIfxTok* const t = &toks[j];
        if (t->kind == WF_IFX_OP && t->tok == WF_TOK_LPAREN) pd += 1u;
        else if (t->kind == WF_IFX_OP && t->tok == WF_TOK_RPAREN && pd > 0u) pd -= 1u;
        else if (t->kind == WF_IFX_OP && (t->tok == WF_TOK_RPAREN || t->tok == WF_TOK_COMMA) && pd == 0u)
        {
            ok = na < 16u;
            if (ok)
            {
                as[na] = start;
                ae[na] = j;
                na += 1u;
            }
            start = j + 1u;
            closed = t->tok == WF_TOK_RPAREN;
        }
        else if (t->kind == WF_IFX_PARAM || t->kind == WF_IFX_PASTE)
        {
            ok = false;
        }
        j += 1u;
    }
    // `F()` passes one empty argument; a macro without parameters takes none.
    if (ok && closed && m->param_count == 0u && na == 1u && as[0] == ae[0]) na = 0u;
    ok = ok && closed && na == (uint32_t)m->param_count;
    if (__builtin_expect(ok && eng->hdr_rec_active, 0)) wf_hdr_rec_use_macro_cold(eng, mid);
    WfIfxTok* const sub = wf_ifx_take(x, BUSTER_WF_IFX_MAX_TOKS);
    ok = ok && sub != NULL;
    uint32_t ns = 0u;
    for (uint32_t b = 0u; ok && b < m->tok_count; b += 1u)
    {
        const uint32_t ti = m->tok_start + b;
        WfIfxTok t;
        ok = wf_ifx_from_pp(eng, eng->pp_tok_kind[ti], eng->pp_tok_flags[ti], eng->pp_tok_data[ti], &t);
        if (ok && t.kind == WF_IFX_PARAM)
        {
            ok = t.id < na;
            if (ok)
            {
                const uint32_t pi = t.id;
                if ((t.uns & BUSTER_WF_PP_PARAM_RAW) != 0u)
                {
                    // Next to `##`: the argument's tokens as written.
                    ok = ae[pi] > as[pi];
                    for (uint32_t k = as[pi]; ok && k < ae[pi]; k += 1u) ok = wf_ifx_push(sub, &ns, &toks[k]);
                }
                else
                {
                    ok = wf_ifx_expand(x, toks + as[pi], ae[pi] - as[pi], sub, &ns, true, depth + 1u);
                }
            }
        }
        else if (ok)
        {
            ok = wf_ifx_push(sub, &ns, &t);
        }
    }
    // Pastes: `a ## b` becomes one identifier.
    uint32_t w = 0u;
    for (uint32_t r = 0u; ok && r < ns; r += 1u)
    {
        if (sub[r].kind == WF_IFX_PASTE)
        {
            ok = w > 0u && r + 1u < ns && sub[r + 1u].kind != WF_IFX_PASTE;
            if (ok)
            {
                WfIfxTok pt;
                ok = wf_ifx_paste(x, &sub[w - 1u], &sub[r + 1u], &pt);
                sub[w - 1u] = pt;
                r += 1u;
            }
        }
        else
        {
            sub[w++] = sub[r];
        }
    }
    ok = ok && x->nhide < BUSTER_WF_IFX_MAX_DEPTH;
    if (ok)
    {
        x->hide[x->nhide++] = mid;
        ok = wf_ifx_expand(x, sub, w, out, nout, false, depth + 1u);
        x->nhide -= 1u;
    }
    if (sub != NULL) wf_ifx_give(x, BUSTER_WF_IFX_MAX_TOKS);
    *next = j;
    return ok;
}

// Expands toks[0..n) into out. keep_fn_names keeps a function-like macro's name that ends the run as a name, for an
// argument's prescan; elsewhere such a name refuses the line, since the tokens after the run could invoke it.
static bool wf_ifx_expand(WfIfx* x, const WfIfxTok* toks, uint32_t n, WfIfxTok* out, uint32_t* nout, bool keep_fn_names, uint32_t depth)
{
    WfEngine* const eng = x->eng;
    bool ok = depth < BUSTER_WF_IFX_MAX_DEPTH;
    uint32_t i = 0u;
    while (ok && i < n)
    {
        const WfIfxTok t = toks[i];
        if (t.kind != WF_IFX_ID)
        {
            ok = t.kind != WF_IFX_PARAM && t.kind != WF_IFX_PASTE && wf_ifx_push(out, nout, &t);
            i += 1u;
            continue;
        }
        if (t.tok == WF_IFX_SP_TABLE && t.id == eng->defined_ident_id)
        {
            int64_t v = 0;
            uint32_t nx = i;
            ok = wf_ifx_defined(x, toks, n, i, &v, &nx);
            const WfIfxTok nt = wf_ifx_num(v, false);
            ok = ok && wf_ifx_push(out, nout, &nt);
            i = nx;
            continue;
        }
        // A name from the line or a paste is looked up here, where it is used; its hash goes to the records.
        uint32_t id = t.id;
        uint32_t hash = 0u;
        const bool by_name = t.tok != WF_IFX_SP_TABLE;
        const uint8_t* const name = by_name ? wf_ifx_spelling(x, &t) : NULL;
        if (by_name)
        {
            id = eng->has_defines ? wf_lookup_ident_bloom_hit(eng, name, t.u.s.len, &hash) : 0u;
            if (hash == 0u) hash = t.u.s.len <= 24u ? wf_hash_24_u32(name, t.u.s.len) : wf_hash_long(name, t.u.s.len);
        }
        ok = id == 0u || (id != eng->has_builtin_id && id != eng->has_attribute_id && id != eng->has_feature_id &&
                          id != eng->has_extension_id && id != eng->has_include_id && id != eng->has_include_next_id &&
                          id != eng->defined_ident_id);
        if (!ok) break;
        const bool is_mac = id != 0u && id < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
        const uint32_t mid = is_mac ? eng->macro_of_ident[id] : 0u;
        WfIfxTok zero = wf_ifx_num(0, false);
        if (mid == 0u)
        {
            // Not a macro: 0, unless defined some other way (a builtin name), which the general evaluator decides.
            ok = !wf_pp_id_is_defined(eng, id);
            if (ok && __builtin_expect(eng->hdr_rec_active, 0))
            {
                if (by_name) wf_hdr_rec_dep_cold(eng, name, t.u.s.len, hash, 0u, 0u);
                else wf_hdr_rec_dep_id_cold(eng, id, 0u, 0u);
            }
            ok = ok && wf_ifx_push(out, nout, &zero);
            i += 1u;
            continue;
        }
        WfMacro* const m = &eng->macros[mid];
        if (wf_ifx_hidden(x, mid))
        {
            if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_use_macro_cold(eng, mid);
            ok = wf_ifx_push(out, nout, &zero);
            i += 1u;
            continue;
        }
        // An object-like macro whose body is a plain integer carries its value (BUSTER_WF_MAC_HAS_INT), even while
        // its body waits unparsed (WF_MAC_LAZY); other lazy macros are parsed as wf_pp_get_macro does.
        const bool int_val = (m->flags & BUSTER_WF_MAC_HAS_INT) != 0u && m->mac_kind != WF_MAC_FUNC &&
                             (m->mac_kind != WF_MAC_SINGLE || m->single_kind == WF_TOK_INT);
        if (!int_val && m->mac_kind == WF_MAC_LAZY) wf_pp_materialize_macro_cold(eng, mid);
        if (int_val || m->mac_kind == WF_MAC_SINGLE)
        {
            if (__builtin_expect(eng->hdr_rec_active, 0))
            {
                if (int_val && by_name) wf_hdr_rec_dep_cold(eng, name, t.u.s.len, hash, 1u, eng->macro_def_hash[mid]);
                else wf_hdr_rec_use_macro_cold(eng, mid);
            }
            if (int_val)
            {
                zero.u.val = m->const_int_val;
                ok = wf_ifx_push(out, nout, &zero);
            }
            else
            {
                WfIfxTok bt;
                ok = wf_ifx_from_pp(eng, m->single_kind, 0u, m->single_data, &bt) && bt.kind != WF_IFX_PARAM && bt.kind != WF_IFX_PASTE &&
                     x->nhide < BUSTER_WF_IFX_MAX_DEPTH;
                if (ok)
                {
                    x->hide[x->nhide++] = mid;
                    ok = wf_ifx_expand(x, &bt, 1u, out, nout, false, depth + 1u);
                    x->nhide -= 1u;
                }
            }
            i += 1u;
            continue;
        }
        if (m->mac_kind == WF_MAC_OBJECT)
        {
            if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_use_macro_cold(eng, mid);
            WfIfxTok* const body = m->tok_count <= BUSTER_WF_IFX_MAX_TOKS ? wf_ifx_take(x, m->tok_count) : NULL;
            ok = body != NULL && x->nhide < BUSTER_WF_IFX_MAX_DEPTH;
            for (uint32_t b = 0u; ok && b < m->tok_count; b += 1u)
            {
                const uint32_t ti = m->tok_start + b;
                ok = wf_ifx_from_pp(eng, eng->pp_tok_kind[ti], eng->pp_tok_flags[ti], eng->pp_tok_data[ti], &body[b]) &&
                     body[b].kind != WF_IFX_PARAM && body[b].kind != WF_IFX_PASTE;
            }
            if (ok)
            {
                x->hide[x->nhide++] = mid;
                ok = wf_ifx_expand(x, body, m->tok_count, out, nout, false, depth + 1u);
                x->nhide -= 1u;
            }
            if (body != NULL) wf_ifx_give(x, m->tok_count);
            i += 1u;
            continue;
        }
        if (m->mac_kind == WF_MAC_FUNC)
        {
            const bool called = i + 1u < n && toks[i + 1u].kind == WF_IFX_OP && toks[i + 1u].tok == WF_TOK_LPAREN;
            if (called)
            {
                uint32_t nx = i;
                ok = wf_ifx_invoke(x, mid, toks, n, i, out, nout, depth, &nx);
                i = nx;
            }
            else if (i + 1u < n)
            {
                // A function-like name not followed by '(' is a name: 0.
                if (__builtin_expect(eng->hdr_rec_active, 0)) wf_hdr_rec_use_macro_cold(eng, mid);
                ok = wf_ifx_push(out, nout, &zero);
                i += 1u;
            }
            else
            {
                // It ends the run: kept for an argument's prescan, refused elsewhere.
                ok = keep_fn_names && wf_ifx_push(out, nout, &t);
                i += 1u;
            }
            continue;
        }
        ok = false;
    }
    return ok;
}

// Turns the line into tokens, skipping comments and splices. False to refuse.
static bool wf_ifx_tokenize(WfIfx* x, const uint8_t* s, uint32_t n, WfIfxTok* out, uint32_t* nout)
{
    uint32_t i = 0u;
    bool ok = true;
    while (ok && i < n)
    {
        const uint8_t c = s[i];
        const uint8_t c1 = i + 1u < n ? s[i + 1u] : 0u;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        {
            i = wf_if_ws_run_end(s, i + 1u, n);
            continue;
        }
        if (c == '\\')
        {
            // A splice; any other backslash is refused.
            const uint32_t w = c1 == '\n' ? 2u : ((c1 == '\r' && i + 2u < n && s[i + 2u] == '\n') ? 3u : 0u);
            ok = w != 0u;
            i += w;
            continue;
        }
        if (c == '/' && c1 == '/')
        {
            i = n;
            continue;
        }
        if (c == '/' && c1 == '*')
        {
            uint32_t k = i + 2u;
            while (k + 1u < n && !(s[k] == '*' && s[k + 1u] == '/')) k += 1u;
            ok = k + 1u < n;
            i = k + 2u;
            continue;
        }
        WfIfxTok t;
        t.kind = WF_IFX_OP;
        t.tok = 0u;
        t.uns = 0u;
        t.pad = 0u;
        t.id = 0u;
        t.u.val = 0;
        if (wf_ident_char_lut[c] != 0u)
        {
            const uint32_t e = wf_if_ident_end(s, i, n);
            // A name or number cut by a splice is refused.
            ok = !(e < n && s[e] == '\\');
            if ((uint8_t)(c - '0') > 9u)
            {
                t.kind = WF_IFX_ID;
                t.tok = WF_IFX_SP_LINE;
                t.u.s.off = i;
                t.u.s.len = e - i;
                if (e - i == 7u && memcmp(s + i, "defined", 7u) == 0)
                {
                    t.tok = WF_IFX_SP_TABLE;
                    t.id = x->eng->defined_ident_id;
                    ok = ok && t.id != 0u;
                }
            }
            else
            {
                ok = ok && !(e < n && (s[e] == '.' || ((s[e] == '+' || s[e] == '-') && (s[e - 1u] == 'e' || s[e - 1u] == 'E' || s[e - 1u] == 'p' || s[e - 1u] == 'P'))));
                uint32_t d = e;
                while (d > i + 1u && (s[d - 1u] == 'l' || s[d - 1u] == 'L')) d -= 1u;
                uint64_t v = 0u;
                uint32_t k = i;
                uint32_t base = 10u;
                if (d - i > 2u && s[i] == '0' && (s[i + 1u] == 'x' || s[i + 1u] == 'X'))
                {
                    base = 16u;
                    k = i + 2u;
                }
                else if (s[i] == '0')
                {
                    base = 8u;
                }
                for (; ok && k < d; k += 1u)
                {
                    const uint8_t ch = s[k];
                    uint32_t dv = 99u;
                    if ((uint8_t)(ch - '0') <= 9u) dv = (uint32_t)(ch - '0');
                    else if (base == 16u && (uint8_t)((ch | 0x20u) - 'a') <= 5u) dv = (uint32_t)((ch | 0x20u) - 'a') + 10u;
                    ok = dv < base && v <= (UINT64_C(0x7fffffffffffffff) - dv) / base;
                    v = v * base + dv;
                }
                t.kind = WF_IFX_NUM;
                t.u.val = (int64_t)v;
            }
            ok = ok && wf_ifx_push(out, nout, &t);
            i = e;
            continue;
        }
        uint32_t w = 1u;
        switch (c)
        {
            case '(': t.tok = WF_TOK_LPAREN; break;
            case ')': t.tok = WF_TOK_RPAREN; break;
            case ',': t.tok = WF_TOK_COMMA; break;
            case '?': t.tok = WF_TOK_QUESTION; break;
            case ':': t.tok = WF_TOK_COLON; break;
            case '~': t.tok = WF_TOK_BITNOT; break;
            case '+': t.tok = WF_TOK_PLUS; break;
            case '-': t.tok = WF_TOK_MINUS; break;
            case '*': t.tok = WF_TOK_STAR; break;
            case '/': t.tok = WF_TOK_SLASH; break;
            case '%': t.tok = WF_TOK_PERCENT; break;
            case '^': t.tok = WF_TOK_BITXOR; break;
            case '!': if (c1 == '=') { t.tok = WF_TOK_NE; w = 2u; } else t.tok = WF_TOK_LNOT; break;
            case '=': if (c1 == '=') { t.tok = WF_TOK_EQ; w = 2u; } break;
            case '<': if (c1 == '<') { t.tok = WF_TOK_SHL; w = 2u; } else if (c1 == '=') { t.tok = WF_TOK_LE; w = 2u; } else t.tok = WF_TOK_LT; break;
            case '>': if (c1 == '>') { t.tok = WF_TOK_SHR; w = 2u; } else if (c1 == '=') { t.tok = WF_TOK_GE; w = 2u; } else t.tok = WF_TOK_GT; break;
            case '&': if (c1 == '&') { t.tok = WF_TOK_LAND; w = 2u; } else t.tok = WF_TOK_AMP; break;
            case '|': if (c1 == '|') { t.tok = WF_TOK_LOR; w = 2u; } else t.tok = WF_TOK_BITOR; break;
            default: break;
        }
        // Not #if operators: assignments (`+=`, `<<=`), `++`, `--`, `->` and the digraphs `<:`, `<%`, `%>`, `%:`.
        const uint8_t cw = i + w < n ? s[i + w] : 0u;
        const bool assign = cw == '=' && (t.tok == WF_TOK_PLUS || t.tok == WF_TOK_MINUS || t.tok == WF_TOK_STAR || t.tok == WF_TOK_SLASH ||
                                          t.tok == WF_TOK_PERCENT || t.tok == WF_TOK_BITXOR || t.tok == WF_TOK_AMP || t.tok == WF_TOK_BITOR ||
                                          t.tok == WF_TOK_SHL || t.tok == WF_TOK_SHR);
        const bool other = (c == '+' && c1 == '+') || (c == '-' && (c1 == '-' || c1 == '>')) || (c == '<' && (c1 == ':' || c1 == '%')) ||
                           (c == '%' && (c1 == '>' || c1 == ':'));
        ok = t.tok != 0u && !assign && !other && wf_ifx_push(out, nout, &t);
        i += w;
    }
    return ok;
}

// Binary operators: the general evaluator's code and precedence (0: not a binary operator).
static inline uint32_t wf_ifx_binop(uint8_t tok, uint32_t* prec)
{
    uint32_t op = 0u;
    uint32_t p = 0u;
    switch (tok)
    {
        case WF_TOK_LOR:     op = 1u;  p = 3u;  break;
        case WF_TOK_LAND:    op = 2u;  p = 4u;  break;
        case WF_TOK_BITOR:   op = 3u;  p = 5u;  break;
        case WF_TOK_BITXOR:  op = 4u;  p = 6u;  break;
        case WF_TOK_AMP:     op = 5u;  p = 7u;  break;
        case WF_TOK_EQ:      op = 6u;  p = 8u;  break;
        case WF_TOK_NE:      op = 7u;  p = 8u;  break;
        case WF_TOK_LT:      op = 8u;  p = 9u;  break;
        case WF_TOK_LE:      op = 9u;  p = 9u;  break;
        case WF_TOK_GT:      op = 10u; p = 9u;  break;
        case WF_TOK_GE:      op = 11u; p = 9u;  break;
        case WF_TOK_SHL:     op = 12u; p = 10u; break;
        case WF_TOK_SHR:     op = 13u; p = 10u; break;
        case WF_TOK_PLUS:    op = 14u; p = 11u; break;
        case WF_TOK_MINUS:   op = 15u; p = 11u; break;
        case WF_TOK_STAR:    op = 16u; p = 12u; break;
        case WF_TOK_SLASH:   op = 17u; p = 12u; break;
        case WF_TOK_PERCENT: op = 19u; p = 12u; break;
        default: break;
    }
    *prec = p;
    return op;
}

typedef struct WfIfxParse WfIfxParse;
struct WfIfxParse
{
    const WfIfxTok* t;
    uint32_t n;
    uint32_t i;
    uint32_t depth;
    bool ok;
};

static WfPpVal wf_ifx_parse_expr(WfIfxParse* ps, uint32_t min_prec);

// A unary expression over expanded tokens (numbers and operators).
static WfPpVal wf_ifx_parse_unary(WfIfxParse* ps)
{
    WfPpVal v = { .v = 0, .uns = false };
    ps->depth += 1u;
    ps->ok = ps->ok && ps->i < ps->n && ps->depth < 64u;
    if (ps->ok)
    {
        const WfIfxTok* const t = &ps->t[ps->i];
        ps->i += 1u;
        if (t->kind == WF_IFX_NUM)
        {
            v.v = t->u.val;
            v.uns = t->uns != 0u;
        }
        else if (t->kind == WF_IFX_OP && (t->tok == WF_TOK_LNOT || t->tok == WF_TOK_BITNOT || t->tok == WF_TOK_MINUS || t->tok == WF_TOK_PLUS))
        {
            WfPpVal vs[2];
            uint32_t vsp = 1u;
            vs[0] = wf_ifx_parse_unary(ps);
            const uint8_t uop = t->tok == WF_TOK_LNOT ? 20u : (t->tok == WF_TOK_BITNOT ? 21u : (t->tok == WF_TOK_MINUS ? 22u : 23u));
            wf_pp_eval_apply_cold(vs, &vsp, uop);
            v = vs[0];
        }
        else if (t->kind == WF_IFX_OP && t->tok == WF_TOK_LPAREN)
        {
            v = wf_ifx_parse_expr(ps, 2u);
            ps->ok = ps->ok && ps->i < ps->n && ps->t[ps->i].kind == WF_IFX_OP && ps->t[ps->i].tok == WF_TOK_RPAREN;
            ps->i += 1u;
        }
        else
        {
            ps->ok = false;
        }
    }
    ps->depth -= 1u;
    return v;
}

// Precedence climbing over the general evaluator's levels: ?: is 2 (right to left), || 3 ... * / % 12.
static WfPpVal wf_ifx_parse_expr(WfIfxParse* ps, uint32_t min_prec)
{
    WfPpVal lhs = wf_ifx_parse_unary(ps);
    bool more = true;
    while (ps->ok && more && ps->i < ps->n)
    {
        const WfIfxTok* const t = &ps->t[ps->i];
        uint32_t prec = 0u;
        const uint32_t op = t->kind == WF_IFX_OP ? wf_ifx_binop(t->tok, &prec) : 0u;
        if (op != 0u && prec >= min_prec)
        {
            ps->i += 1u;
            WfPpVal vs[2];
            uint32_t vsp = 2u;
            vs[0] = lhs;
            vs[1] = wf_ifx_parse_expr(ps, prec + 1u);
            wf_pp_eval_apply_cold(vs, &vsp, (uint8_t)op);
            lhs = vs[0];
        }
        else if (t->kind == WF_IFX_OP && t->tok == WF_TOK_QUESTION && min_prec <= 2u)
        {
            ps->i += 1u;
            const WfPpVal tv = wf_ifx_parse_expr(ps, 2u);
            ps->ok = ps->ok && ps->i < ps->n && ps->t[ps->i].kind == WF_IFX_OP && ps->t[ps->i].tok == WF_TOK_COLON;
            ps->i += 1u;
            const WfPpVal fv = wf_ifx_parse_expr(ps, 2u);
            WfPpVal r = (lhs.v != 0) ? tv : fv;
            r.uns = tv.uns || fv.uns;
            lhs = r;
        }
        else
        {
            more = false;
        }
    }
    return lhs;
}

// The value of the name at s[ns], len bytes, in a #if line s[0..n), for wf_try_eval_if_flat's atoms. An undefined
// name and a plain integer macro are wf_try_get_macro_int_exact's. Any other macro is expanded alone, with its
// parenthesized arguments when it is a function-like macro that is called, and must give one atom (a number, or a
// prefix operator or parenthesized expression over the whole expansion), so C's precedence holds around it. *io_i
// becomes the index after the name and its call. False to refuse the line (wf_pp_eval_if_cold takes it).
BUSTER_WF_WARM_FE
static bool wf_pp_if_name_value(WfEngine* eng, const uint8_t* s, uint32_t ns, uint32_t len, uint32_t* io_i, uint32_t n, int64_t* out_val)
{
    bool ok = wf_try_get_macro_int_exact(eng, s + ns, len, out_val);
    if (!ok && eng->has_defines)
    {
        uint32_t hash = 0u;
        const uint32_t id = wf_lookup_ident_bloom_hit(eng, s + ns, len, &hash);
        const bool is_mac = id != 0u && id < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
        const uint32_t mid = is_mac ? eng->macro_of_ident[id] : 0u;
        ok = mid != 0u;
        uint32_t end = ns + len;
        if (ok)
        {
            WfMacro* const m = &eng->macros[mid];
            const bool int_val = (m->flags & BUSTER_WF_MAC_HAS_INT) != 0u && m->mac_kind != WF_MAC_FUNC &&
                                 (m->mac_kind != WF_MAC_SINGLE || m->single_kind == WF_TOK_INT);
            if (!int_val && m->mac_kind == WF_MAC_LAZY) wf_pp_materialize_macro_cold(eng, mid);
            if (m->mac_kind == WF_MAC_FUNC)
            {
                // Called: the arguments run to the matching ')' (comments, splices and quotes refuse the line).
                uint32_t j = wf_if_ws_run_end(s, end, n);
                ok = j < n && s[j] == '(';
                uint32_t pd = 0u;
                bool closed = false;
                while (ok && j < n && !closed)
                {
                    const uint8_t c = s[j];
                    ok = c != '/' && c != '\\' && c != '"' && c != '\'';
                    if (c == '(') pd += 1u;
                    else if (c == ')') { pd -= 1u; closed = pd == 0u; }
                    j += 1u;
                }
                ok = ok && closed;
                end = j;
            }
        }
        WfIfx x;
        x.eng = eng;
        x.line = s + ns;
        x.nhide = 0u;
        x.pbuf_used = 0u;
        x.pool_used = 0u;
        WfIfxTok* const toks = wf_ifx_take(&x, BUSTER_WF_IFX_MAX_TOKS);
        WfIfxTok* const fin = wf_ifx_take(&x, BUSTER_WF_IFX_MAX_TOKS);
        uint32_t nt = 0u;
        uint32_t nf = 0u;
        ok = ok && wf_ifx_tokenize(&x, s + ns, end - ns, toks, &nt) && nt > 0u;
        ok = ok && wf_ifx_expand(&x, toks, nt, fin, &nf, false, 0u) && nf > 0u;
        if (ok)
        {
            WfIfxParse ps = { .t = fin, .n = nf, .i = 0u, .depth = 0u, .ok = true };
            const WfPpVal r = wf_ifx_parse_unary(&ps);
            ok = ps.ok && ps.i == nf && !r.uns;
            if (ok)
            {
                *out_val = r.v;
                *io_i = end;
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 9. Tile-Level AVX-512 Macro Detection & Fast-Path / Prosser Expansion
// ---------------------------------------------------------------------------

static inline bool wf_pp_id_is_macro_bit(const WfEngine* eng, uint32_t id)
{
    return id < BUSTER_WF_MAX_IDENTS && (((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u);
}

static inline bool wf_pp_single_is_plain(const WfEngine* eng, const WfMacro* mac)
{
    bool result;
    if (mac->mac_kind != WF_MAC_SINGLE)
    {
        result = false;
    }
    else
    {
        const uint8_t sk = mac->single_kind;
        if (sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST))
        {
            result = !wf_pp_id_is_macro_bit(eng, mac->single_data);
        }
        else
        {
            result = sk != WF_TOK_MACRO_IDENT && sk != WF_TOK_OTHER && sk != WF_TOK_PP_EMPTY && sk != WF_TOK_PP_PLACEMARKER;
        }
    }
    return result;
}

static inline uint32_t wf_pp_find_next_macro(const uint8_t* kinds, uint32_t i, uint32_t count)
{
    uint32_t result;
    bool done = false;
    const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
    while (i + 64u <= count)
    {
        const uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(kinds + i)), vmac);
        if (m != 0u)
        {
            result = i + (uint32_t)__builtin_ctzll(m);
            done = true;
            break;
        }
        i += 64u;
    }
    if (!done)
    {
        while (i < count && kinds[i] != WF_TOK_MACRO_IDENT) i += 1u;
        result = i;
    }
    return result;
}

BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint32_t wf_pp_skip_balanced_parens(
    const uint8_t* kinds, uint32_t lparen_pos, uint32_t count, bool* out_closed)
{
    uint32_t result;
    bool done = false;
    uint32_t q = lparen_pos + 1u;
    uint32_t pd = 1u;
    const __m512i v_lp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i v_rp = _mm512_set1_epi8((char)WF_TOK_RPAREN);
    while (!done && q + 64u <= count && pd > 0u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(kinds + q));
        uint64_t mlp = (uint64_t)_mm512_cmpeq_epi8_mask(v, v_lp);
        uint64_t mrp = (uint64_t)_mm512_cmpeq_epi8_mask(v, v_rp);
        uint64_t both = mlp | mrp;
        while (both != 0u && pd > 0u)
        {
            const uint32_t b = (uint32_t)__builtin_ctzll(both);
            both &= both - 1u;
            if ((mlp >> b) & 1u) pd += 1u;
            else pd -= 1u;
            if (pd == 0u)
            {
                *out_closed = true;
                result = q + b + 1u;
                done = true;
                break;
            }
        }
        if (!done)
        {
            q += 64u;
        }
    }
    if (!done)
    {
        while (q < count && pd > 0u)
        {
            const uint8_t k = kinds[q++];
            if (k == WF_TOK_LPAREN) pd += 1u;
            else if (k == WF_TOK_RPAREN) pd -= 1u;
        }
        *out_closed = (pd == 0u);
        result = q;
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_pp_skip_balanced_parens_fast(
    const uint8_t* kinds, uint32_t lparen_pos, uint32_t count, bool* out_closed)
{
    uint32_t result;
    bool done = false;
    const uint32_t q = lparen_pos + 1u;
    if (__builtin_expect(q < count, 1))
    {
        const uint32_t rem = count - q;
        const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
        const __m512i v = _mm512_maskz_loadu_epi8(rm, kinds + q);
        const uint64_t mrp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, v, _mm512_set1_epi8((char)WF_TOK_RPAREN));
        const uint64_t mlp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, v, _mm512_set1_epi8((char)WF_TOK_LPAREN));
        if (__builtin_expect(mrp != 0u, 1))
        {
            const uint32_t rp = (uint32_t)__builtin_ctzll(mrp);
            if (__builtin_expect((mlp & ((UINT64_C(1) << rp) - 1u)) == 0u, 1))
            {
                *out_closed = true;
                result = q + rp + 1u;
                done = true;
            }
        }
    }
    if (!done)
    {
        result = wf_pp_skip_balanced_parens(kinds, lparen_pos, count, out_closed);
    }
    return result;
}

static inline uint8_t wf_pp_space_flag_at(const WfEngine* eng, const WfTile* tile, uint32_t ti)
{
    uint8_t result;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t ck = kinds[ti];
    const uint8_t pk = kinds[ti - 1u];
    const bool cur_off = (ck == WF_TOK_STR || (ck >= WF_TOK_LPAREN && ck <= WF_TOK_INC)) &&
                         datas[ti] > eng->cur_src_start && datas[ti] < eng->cur_src_end;
    uint32_t prev_len = 0u;
    if (pk >= WF_TOK_LPAREN && pk <= WF_TOK_INC)
    {
        prev_len = wf_punct_tok_len(pk);
    }
    else if (pk == WF_TOK_STR && datas[ti - 1u] >= eng->cur_src_start && datas[ti - 1u] < eng->cur_src_end)
    {
        prev_len = (uint32_t)(wf_scan_string(eng->src, datas[ti - 1u], eng->cur_src_end) - datas[ti - 1u]);
    }
    const bool prev_off = prev_len != 0u &&
                          datas[ti - 1u] >= eng->cur_src_start &&
                          datas[ti - 1u] + prev_len < eng->cur_src_end;
    if (cur_off && prev_off)
    {
        result = (datas[ti - 1u] + prev_len != datas[ti]) ? BUSTER_WF_PP_SPACE : 0u;
    }
    else
    {
        if (cur_off)
        {
            const uint8_t b = eng->src[datas[ti] - 1u];
            result = (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' || b == '\v' || b == '/') ? BUSTER_WF_PP_SPACE : 0u;
        }
        else
        {
            if (prev_off)
            {
                const uint8_t b = eng->src[datas[ti - 1u] + prev_len];
                result = (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' || b == '\v' || b == '/') ? BUSTER_WF_PP_SPACE : 0u;
            }
            else
            {
                result = BUSTER_WF_PP_SPACE;
            }
        }
    }
    return result;
}

// Out-of-line bulk 64-token AVX-512 SoA copy (keeps wf_pp_expand_tile_slow_cold & phase2_cold compact in L1I!).
BUSTER_WF_WARM_FE
static void wf_soa_copy_large(
    uint8_t* dst_k, uint32_t* dst_d,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t n)
{
    uint32_t i = 0u;
    while (i + 64u <= n)
    {
        const __m512i vk = _mm512_loadu_si512((const void*)(src_k + i));
        const __m512i vd0 = _mm512_loadu_si512((const void*)(src_d + i));
        const __m512i vd1 = _mm512_loadu_si512((const void*)(src_d + i + 16u));
        const __m512i vd2 = _mm512_loadu_si512((const void*)(src_d + i + 32u));
        const __m512i vd3 = _mm512_loadu_si512((const void*)(src_d + i + 48u));
        _mm512_storeu_si512((void*)(dst_k + i), vk);
        _mm512_storeu_si512((void*)(dst_d + i), vd0);
        _mm512_storeu_si512((void*)(dst_d + i + 16u), vd1);
        _mm512_storeu_si512((void*)(dst_d + i + 32u), vd2);
        _mm512_storeu_si512((void*)(dst_d + i + 48u), vd3);
        i += 64u;
    }
    const uint32_t rem = n - i;
    if (rem != 0u)
    {
        const __mmask64 km64 = (__mmask64)((UINT64_C(1) << rem) - 1u);
        _mm512_mask_storeu_epi8(dst_k + i, km64, _mm512_maskz_loadu_epi8(km64, src_k + i));
        uint32_t j = 0u;
        while (j + 16u <= rem)
        {
            _mm512_storeu_si512((void*)(dst_d + i + j), _mm512_loadu_si512((const void*)(src_d + i + j)));
            j += 16u;
        }
        if (j < rem)
        {
            const __mmask16 km16 = (__mmask16)((1u << (rem - j)) - 1u);
            _mm512_mask_storeu_epi32(dst_d + i + j, km16, _mm512_maskz_loadu_epi32(km16, src_d + i + j));
        }
    }
}

// Branchless inline AVX-512 SoA token copy for 1..64 tokens (ZERO call / ZERO vzeroupper on Phase 2 runs!).
static inline __attribute__((always_inline)) void wf_soa_copy_le64(
    uint8_t* dst_k, uint32_t* dst_d,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t n)
{
    if (__builtin_expect(n <= 16u, 1))
    {
        if (__builtin_expect(n != 0u, 1))
        {
            const __mmask16 km = (__mmask16)((1u << n) - 1u);
            _mm_mask_storeu_epi8(dst_k, km, _mm_maskz_loadu_epi8(km, src_k));
            _mm512_mask_storeu_epi32(dst_d, km, _mm512_maskz_loadu_epi32(km, src_d));
        }
    }
    else
    {
        const __mmask64 km64 = (n == 64u) ? ~(__mmask64)0 : (__mmask64)((UINT64_C(1) << n) - 1u);
        _mm512_mask_storeu_epi8(dst_k, km64, _mm512_maskz_loadu_epi8(km64, src_k));
        _mm512_storeu_si512((void*)dst_d, _mm512_loadu_si512((const void*)src_d));
        if (n <= 32u)
        {
            const __mmask16 km1 = (__mmask16)((1u << (n - 16u)) - 1u);
            _mm512_mask_storeu_epi32(dst_d + 16u, km1, _mm512_maskz_loadu_epi32(km1, src_d + 16u));
        }
        else
        {
            _mm512_storeu_si512((void*)(dst_d + 16u), _mm512_loadu_si512((const void*)(src_d + 16u)));
            if (n <= 48u)
            {
                const __mmask16 km2 = (__mmask16)((1u << (n - 32u)) - 1u);
                _mm512_mask_storeu_epi32(dst_d + 32u, km2, _mm512_maskz_loadu_epi32(km2, src_d + 32u));
            }
            else
            {
                _mm512_storeu_si512((void*)(dst_d + 32u), _mm512_loadu_si512((const void*)(src_d + 32u)));
                const __mmask16 km3 = (n == 64u) ? ~(__mmask16)0 : (__mmask16)((1u << (n - 48u)) - 1u);
                _mm512_mask_storeu_epi32(dst_d + 48u, km3, _mm512_maskz_loadu_epi32(km3, src_d + 48u));
            }
        }
    }
}

// Branchless AVX-512 SoA token copy (<=64-token fast path inline; bulk >64 loop out-of-line!).
static inline __attribute__((always_inline)) void wf_soa_copy(
    uint8_t* dst_k, uint32_t* dst_d,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t n)
{
    if (__builtin_expect(n <= 64u, 1))
    {
        wf_soa_copy_le64(dst_k, dst_d, src_k, src_d, n);
    }
    else
    {
        wf_soa_copy_large(dst_k, dst_d, src_k, src_d, n);
    }
}

// Direct SoA `#param` stringifier (matches wf_pp_stringify_cold byte-for-byte without WfPpTok AoS round-trip!).
BUSTER_WF_WARM_FE
static uint32_t wf_pp_stringify_soa_cold(WfEngine* eng, const WfTile* tile, uint32_t as, uint32_t ae)
{
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint8_t buf[4096];
    uint32_t w = 0u;
    buf[w++] = '"';
    for (uint32_t ti = as; ti < ae && w + 8u < sizeof(buf); ti += 1u)
    {
        const uint8_t k = kinds[ti];
        if (k == WF_TOK_PP_PLACEMARKER) continue;
        if (ti > as && wf_pp_space_flag_at(eng, tile, ti) != 0u && w > 1u && buf[w - 1u] != ' ')
        {
            buf[w++] = ' ';
        }
        uint8_t sp[1024];
        uint32_t sl = 0u;
        if (k == WF_TOK_PP_NUMBER && datas[ti] < eng->src_arena_used)
        {
            sl = wf_pp_num_len_from_src(eng->src, datas[ti], eng->src_arena_used);
            if (sl >= sizeof(sp)) sl = (uint32_t)sizeof(sp) - 1u;
            memcpy(sp, eng->src + datas[ti], sl);
        }
        else
        {
            WfPpTok tmp = { .kind = k, .len = 0u, .flags = 0u, .hs_len = 0u, .data = datas[ti], .src_off = 0u, .hs_off = 0u };
            sl = wf_pp_spell_tok_cold(eng, &tmp, sp, (uint32_t)sizeof(sp) - 1u);
        }
        if (k == WF_TOK_STR)
        {
            for (uint32_t j = 0u; j < sl && w + 4u < sizeof(buf); j += 1u)
            {
                if (sp[j] == '\\' || sp[j] == '"') buf[w++] = '\\';
                buf[w++] = sp[j];
            }
        }
        else
        {
            const uint32_t rem = (uint32_t)sizeof(buf) - 4u - w;
            const uint32_t cp = sl < rem ? sl : rem;
            if (cp > 0u)
            {
                memcpy(buf + w, sp, cp);
                w += cp;
            }
        }
    }
    buf[w++] = '"';
    return wf_src_arena_copy_literal_cold(eng, buf, w, 0u);
}

static inline uint32_t wf_pp_resolve_inv_soff(
    const WfEngine* eng, const WfTile* tile, uint32_t start_count, uint32_t split_w,
    const uint8_t* out_k, const uint32_t* out_d, uint32_t out_n,
    uint32_t in_i, uint32_t count, uint32_t* dl_cursor, uint32_t* last_soff)
{
    uint32_t result;
    bool done = false;
    while (*dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[*dl_cursor] < in_i) *dl_cursor += 1u;
    if (*dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[*dl_cursor] == in_i)
    {
        const uint32_t d_off = tile->dyn_line_off[*dl_cursor];
        if (d_off > *last_soff) *last_soff = d_off;
        result = d_off;
    }
    else
    {
        if (in_i + 1u < count)
        {
            const uint8_t nk1 = tile->kind[in_i + 1u];
            const uint32_t nd1 = tile->data[in_i + 1u];
            if ((nk1 == WF_TOK_STR || (nk1 >= WF_TOK_LPAREN && nk1 <= WF_TOK_INC)) &&
                nd1 >= eng->cur_src_start && nd1 < eng->cur_src_end)
            {
                if (nd1 > *last_soff) *last_soff = nd1;
                result = nd1;
                done = true;
            }
        }
        if (!done)
        {
            if (out_n > split_w)
            {
                const uint32_t lb = (out_n > split_w + 16u) ? (out_n - 16u) : split_w;
                for (uint32_t bi = out_n; bi > lb; bi -= 1u)
                {
                    const uint8_t pk = out_k[bi - 1u];
                    const uint32_t pd = out_d[bi - 1u];
                    if ((pk == WF_TOK_STR || (pk >= WF_TOK_LPAREN && pk <= WF_TOK_INC)) &&
                        pd >= eng->cur_src_start && pd < eng->cur_src_end)
                    {
                        if (pd > *last_soff) *last_soff = pd;
                        result = *last_soff;
                        done = true;
                        break;
                    }
                }
            }
            else if (split_w > start_count)
            {
                const uint32_t lb = (split_w > start_count + 16u) ? (split_w - 16u) : start_count;
                for (uint32_t bi = split_w; bi > lb; bi -= 1u)
                {
                    const uint8_t pk = tile->kind[bi - 1u];
                    const uint32_t pd = tile->data[bi - 1u];
                    if ((pk == WF_TOK_STR || (pk >= WF_TOK_LPAREN && pk <= WF_TOK_INC)) &&
                        pd >= eng->cur_src_start && pd < eng->cur_src_end)
                    {
                        if (pd > *last_soff) *last_soff = pd;
                        result = *last_soff;
                        done = true;
                        break;
                    }
                }
            }
            if (!done)
            {
                result = *last_soff;
            }
        }
    }
    return result;
}

static inline bool wf_pp_plain_obj_toks(
    WfEngine* eng, uint32_t sub_mid, uint32_t forbid_id, uint32_t* out_cnt, bool* has_flt)
{
    bool result;
    bool done = false;
    WfMacro* const sub = wf_pp_get_macro(eng, sub_mid);
    if (sub->ident_id == forbid_id)
    {
        result = false;
    }
    else
    {
        if ((sub->mac_kind == WF_MAC_OBJECT || sub->mac_kind == WF_MAC_SINGLE) &&
            sub->cached_mode == 5u && wf_pp_plan_valid(eng, sub_mid, sub, eng->pp_macro_gen))
        {
            if ((sub->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) *has_flt = true;
            *out_cnt = (uint32_t)sub->cached_need;
            result = true;
        }
        else
        {
            if (sub->mac_kind == WF_MAC_EMPTY)
            {
                *out_cnt = 0u;
                result = true;
            }
            else
            {
                if (sub->mac_kind == WF_MAC_DYNAMIC)
                {
                    *out_cnt = 1u;
                    result = true;
                }
                else
                {
                    if (wf_pp_single_is_plain(eng, sub))
                    {
                        if (sub->single_kind == WF_TOK_FLOAT) *has_flt = true;
                        *out_cnt = 1u;
                        result = true;
                    }
                    else
                    {
                        if (sub->mac_kind == WF_MAC_OBJECT && (sub->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u && sub->tok_count <= 16u)
                        {
                            const uint32_t s = sub->tok_start;
                            const uint32_t n = sub->tok_count;
                            const uint8_t* const ks = eng->pp_tok_kind + s;
                            const uint32_t* const ds = eng->pp_tok_data + s;
                            for (uint32_t i = 0u; i < n; i += 1u)
                            {
                                const uint8_t k = ks[i];
                                if (k == WF_TOK_FLOAT) *has_flt = true;
                                if (k == WF_TOK_MACRO_IDENT || k == WF_TOK_OTHER || k == WF_TOK_PP_EMPTY ||
                                    k == WF_TOK_PP_PLACEMARKER || k == WF_TOK_PP_PASTE || k == WF_TOK_PP_STR || k == WF_TOK_PP_NUMBER ||
                                    ((k == WF_TOK_IDENT || (k >= WF_TOK_KW_FIRST && k <= WF_TOK_KW_LAST)) &&
                                     ds[i] != sub->ident_id && wf_pp_id_is_macro_bit(eng, ds[i])))
                                {
                                    result = false;
                                    done = true;
                                    break;
                                }
                            }
                            if (!done)
                            {
                                *out_cnt = n;
                                result = true;
                            }
                        }
                        else
                        {
                            result = false;
                        }
                    }
                }
            }
        }
    }
    return result;
}

static inline uint32_t wf_pp_emit_plain_obj(
    WfEngine* eng, WfMacro* sub, uint32_t inv_soff, uint8_t* out_k, uint32_t* out_d, uint32_t out_n)
{
    uint32_t result;
    bool done = false;
    uint32_t smid = 0u;
    if (__builtin_expect(eng->hdr_rec_active, 0))
    {
        smid = sub->ident_id < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[sub->ident_id] : 0u;
        if (smid != 0u) wf_hdr_rec_use_macro_cold(eng, smid);
    }
    if ((sub->mac_kind == WF_MAC_OBJECT || sub->mac_kind == WF_MAC_SINGLE) && sub->cached_mode == 5u)
    {
        if (smid == 0u) smid = sub->ident_id < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[sub->ident_id] : 0u;
        if (wf_pp_plan_valid(eng, smid, sub, eng->pp_macro_gen))
        {
            if (__builtin_expect(eng->hdr_rec_active && smid != 0u, 0))
            {
                wf_pp_replay_flat_deps_cold(eng, smid);
            }
            const uint32_t fn = (uint32_t)sub->cached_need;
            if (fn > 0u)
            {
                const uint32_t fs = sub->param_start;
                wf_soa_copy(out_k + out_n, out_d + out_n,
                            eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                out_n += fn;
            }
            result = out_n;
            done = true;
        }
    }
    if (!done)
    {
        if (sub->mac_kind == WF_MAC_EMPTY)
        {
            result = out_n;
        }
        else
        {
            if (sub->mac_kind == WF_MAC_SINGLE)
            {
                out_k[out_n] = sub->single_kind;
                out_d[out_n] = sub->single_data;
                result = out_n + 1u;
            }
            else
            {
                if (sub->mac_kind == WF_MAC_DYNAMIC)
                {
                    if (sub->dyn_kind == 1u)
                    {
                        out_k[out_n] = WF_TOK_INT;
                        out_d[out_n] = (uint32_t)wf_pp_line_at_off_cold(eng, inv_soff);
                    }
                    else if (sub->dyn_kind == 2u || sub->dyn_kind == 6u)
                    {
                        uint8_t flen = 0u;
                        eng->pp_dyn_unit_bound |= sub->dyn_kind == 6u;
                        const uint32_t soff = wf_pp_get_quoted_file(eng, sub->dyn_kind == 6u ? 0u : eng->inc_depth, &flen);
                        out_k[out_n] = WF_TOK_STR;
                        out_d[out_n] = soff;
                    }
                    else if (sub->dyn_kind == 3u)
                    {
                        out_k[out_n] = WF_TOK_INT;
                        out_d[out_n] = eng->pp_counter++;
                    }
                    else
                    {
                        WfPpTok inv = { .kind = WF_TOK_MACRO_IDENT, .len = 0u, .flags = 0u, .hs_len = 0u, .data = sub->ident_id, .src_off = inv_soff, .hs_off = 0u };
                        const WfPpTok dt = wf_pp_eval_dynamic_cold(eng, sub, &inv);
                        out_k[out_n] = dt.kind;
                        out_d[out_n] = dt.data;
                    }
                    result = out_n + 1u;
                }
                else
                {
                    const uint32_t s = sub->tok_start;
                    const uint32_t n = sub->tok_count;
                    if (n > 0u)
                    {
                        wf_soa_copy(out_k + out_n, out_d + out_n,
                                    eng->pp_tok_kind + s, eng->pp_tok_data + s, n);
                        out_n += n;
                    }
                    result = out_n;
                }
            }
        }
    }
    return result;
}

// Pre-flatten a position-independent WF_MAC_OBJECT / chained WF_MAC_SINGLE once per pp_macro_gen
// (now also caches deterministic ##-paste object macros and tracks transitive sub-macro deps for hdr_rec!).
BUSTER_WF_WARM_FE
static bool wf_pp_try_cache_flat_obj_cold(WfEngine* eng, WfMacro* mac, uint32_t mac_gen, uint32_t work_half)
{
    bool result;
    WfPpTok one = {
        .kind = WF_TOK_MACRO_IDENT,
        .len = 0u,
        .flags = 0u,
        .hs_len = 0u,
        .data = mac->ident_id,
        .src_off = eng->cur_src_start,
        .hs_off = 0u,
    };
    WfPpTok tmp_out[256];
    const uint32_t saved_cap = eng->pp_work_cap;
    eng->pp_work_cap = work_half;
    eng->pp_dep_capture_cnt = 0u;
    eng->pp_dep_capture_on = 1u;
    const uint32_t n_out = wf_pp_expand_stream_cold(eng, &one, 1u, tmp_out, 256u, false, NULL);
    eng->pp_dep_capture_on = 0u;
    eng->pp_work_cap = saved_cap;

    const bool saw_paste = eng->pp_stream_saw_paste;
    bool ok = !eng->pp_stream_saw_dynamic && n_out < 256u;
    uint32_t rn = 0u;
    bool has_flt = false;
    uint8_t last_k = WF_TOK_EOF;
    uint32_t last_d = 0u;
    for (uint32_t i = 0u; ok && i < n_out; i += 1u)
    {
        const uint8_t ek = tmp_out[i].kind;
        if (ek == WF_TOK_OTHER || ek == WF_TOK_PP_EMPTY || ek == WF_TOK_PP_PLACEMARKER) continue;
        if (ek == WF_TOK_MACRO_IDENT || ek == WF_TOK_PP_NUMBER || (saw_paste && ek == WF_TOK_STR))
        {
            ok = false;
            break;
        }
        if (ek == WF_TOK_FLOAT) has_flt = true;
        last_k = ek;
        last_d = tmp_out[i].data;
        rn += 1u;
    }
    // Reject only if the final emitted token is an active WF_MAC_FUNC that could combine with a following `(`.
    if (ok && rn > 0u && (last_k == WF_TOK_IDENT || (last_k >= WF_TOK_KW_FIRST && last_k <= WF_TOK_KW_LAST)) &&
        wf_pp_id_is_macro_bit(eng, last_d))
    {
        const uint32_t lmid = eng->macro_of_ident[last_d];
        const WfMacro* const lmac = lmid != 0u ? wf_pp_get_macro(eng, lmid) : NULL;
        if (lmac != NULL && lmac->mac_kind == WF_MAC_FUNC)
        {
            ok = false;
        }
    }
    const uint32_t mid = mac->ident_id < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[mac->ident_id] : 0u;
    if (ok && eng->pp_tok_used + rn <= eng->pp_tok_cap)
    {
        uint32_t pdeps[128];
        uint32_t npdeps = 0u;
        bool pdep_ovf = (eng->pp_dep_capture_cnt > 64u);
        if (!pdep_ovf)
        {
            wf_pp_save_flat_deps_cold(eng, mid, eng->pp_dep_capture_mids, eng->pp_dep_capture_cnt);
            for (uint32_t i = 0u; i < eng->pp_dep_capture_cnt; i += 1u)
            {
                const uint32_t dm = eng->pp_dep_capture_mids[i];
                if (dm != 0u && dm < BUSTER_WF_MAX_MACROS)
                {
                    if (npdeps < 128u) pdeps[npdeps++] = eng->macros[dm].ident_id;
                    else pdep_ovf = true;
                }
            }
        }
        else if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
        {
            eng->macro_flat_dep[mid] = UINT32_MAX;
        }
        if (mac->mac_kind == WF_MAC_SINGLE)
        {
            const uint8_t sk = mac->single_kind;
            if (sk == WF_TOK_IDENT || (sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST))
            {
                if (npdeps < 128u) pdeps[npdeps++] = mac->single_data;
                else pdep_ovf = true;
            }
        }
        else if (mac->mac_kind == WF_MAC_OBJECT)
        {
            const uint32_t bs = mac->tok_start;
            const uint32_t bn = mac->tok_count;
            for (uint32_t i = 0u; i < bn && !pdep_ovf; i += 1u)
            {
                const uint8_t rk = eng->pp_tok_kind[bs + i];
                if (rk == WF_TOK_IDENT || (rk >= WF_TOK_KW_FIRST && rk <= WF_TOK_KW_LAST))
                {
                    if (npdeps < 128u) pdeps[npdeps++] = eng->pp_tok_data[bs + i];
                    else pdep_ovf = true;
                }
            }
        }
        const uint32_t fstart = eng->pp_tok_used;
        uint32_t wi = fstart;
        for (uint32_t i = 0u; i < n_out; i += 1u)
        {
            const uint8_t ek = tmp_out[i].kind;
            if (ek == WF_TOK_OTHER || ek == WF_TOK_PP_EMPTY || ek == WF_TOK_PP_PLACEMARKER) continue;
            if (ek == WF_TOK_IDENT || (ek >= WF_TOK_KW_FIRST && ek <= WF_TOK_KW_LAST))
            {
                if (npdeps < 128u) pdeps[npdeps++] = tmp_out[i].data;
                else pdep_ovf = true;
            }
            eng->pp_tok_kind[wi] = ek;
            eng->pp_tok_len[wi] = tmp_out[i].len;
            eng->pp_tok_flags[wi] = tmp_out[i].flags;
            eng->pp_tok_data[wi] = tmp_out[i].data;
            wi += 1u;
        }
        eng->pp_tok_used = wi;
        if (npdeps == 0u && !pdep_ovf)
        {
            if (mid != 0u && mid < BUSTER_WF_MAX_MACROS) eng->macro_pdep[mid] = 0u;
        }
        else
        {
            wf_pp_save_plan_deps_cold(eng, mid, pdeps, npdeps, pdep_ovf);
        }
        mac->param_start = fstart;
        mac->cached_need = (uint16_t)rn;
        mac->cached_has_flt = has_flt ? BUSTER_WF_CF_FLT : 0u;
        mac->cached_mode = 5u;
        mac->cached_gen = mac_gen;
        if (mid != 0u && mid < BUSTER_WF_MAX_MACROS && rn <= 64u && mac_gen < 65535u && eng->macro_flat_dep[mid] == 0u)
        {
            eng->mac_fast[mid] = (WfMacFast){
                .fast_tag = 6u,
                .tok_kind = (uint8_t)(rn | (has_flt ? 0x80u : 0u)),
                .aux = (uint16_t)mac_gen,
                .tok_data = fstart,
            };
        }
        result = true;
    }
    else
    {
        if (mid != 0u && mid < BUSTER_WF_MAX_MACROS) eng->macro_pdep[mid] = UINT32_MAX;
        mac->cached_mode = 6u;
        mac->cached_gen = mac_gen;
        result = false;
    }
    return result;
}

BUSTER_WF_WARM_FE
static const WfMacro* wf_pp_resolve_single_chain_cold(WfEngine* eng, const WfMacro* mac)
{
    const WfMacro* result;
    bool done = false;
    const uint32_t orig_id = mac->ident_id;
    const WfMacro* cur = mac;
    for (uint32_t hop = 0u; hop < 4u; hop += 1u)
    {
        const uint8_t sk = cur->single_kind;
        if (sk != WF_TOK_IDENT && !(sk >= WF_TOK_KW_FIRST && sk <= WF_TOK_KW_LAST))
        {
            result = NULL;
            done = true;
            break;
        }
        const uint32_t nid = cur->single_data;
        if (nid == orig_id || !wf_pp_id_is_macro_bit(eng, nid))
        {
            result = cur;
            done = true;
            break;
        }
        const uint32_t nmid = eng->macro_of_ident[nid];
        if (nmid == 0u)
        {
            result = NULL;
            done = true;
            break;
        }
        cur = wf_pp_get_macro(eng, nmid);
        if (cur->mac_kind == WF_MAC_EMPTY)
        {
            result = cur;
            done = true;
            break;
        }
        if (cur->mac_kind != WF_MAC_SINGLE)
        {
            result = NULL;
            done = true;
            break;
        }
        if ((cur->flags & BUSTER_WF_MAC_ALWAYS_PLAIN) != 0u || wf_pp_single_is_plain(eng, cur))
        {
            result = cur;
            done = true;
            break;
        }
    }
    if (!done)
    {
        result = NULL;
    }
    return result;
}

static inline __attribute__((always_inline)) const WfMacro* wf_pp_resolve_single_fast(WfEngine* eng, const WfMacro* mac)
{
    const WfMacro* result;
    if (__builtin_expect(mac->mac_kind == WF_MAC_EMPTY || (mac->flags & BUSTER_WF_MAC_ALWAYS_PLAIN) != 0u, 1))
    {
        result = mac;
    }
    else
    {
        if (__builtin_expect(mac->mac_kind == WF_MAC_SINGLE && wf_pp_single_is_plain(eng, mac), 1))
        {
            result = mac;
        }
        else
        {
            if (mac->mac_kind != WF_MAC_SINGLE)
            {
                result = NULL;
            }
            else
            {
                result = wf_pp_resolve_single_chain_cold(eng, mac);
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static bool wf_pp_try_flatten_func_cold(WfEngine* eng, WfMacro* mac, uint32_t mac_gen);

BUSTER_WF_WARM_FE
static void wf_pp_classify_plain_body_cold(WfEngine* eng, WfMacro* mac, uint32_t mac_gen)
{
    const uint32_t bs = mac->tok_start;
    const uint32_t bn = mac->tok_count;
    const uint8_t* const bks = eng->pp_tok_kind + bs;
    const uint8_t* const bls = eng->pp_tok_len + bs;
    const uint8_t* const bfls = eng->pp_tok_flags + bs;
    const uint32_t* const bds = eng->pp_tok_data + bs;
    bool plain = true;
    bool has_sub = false;
    bool has_uninvoked_func = false;
    bool has_dyn = false;
    bool has_flt = false;
    uint32_t need = 0u;
    uint32_t sub_mids[32];
    uint32_t n_sub_mids = 0u;
    uint32_t pdeps[128];
    uint32_t npdeps = 0u;
    bool pdep_ovf = false;
    for (uint32_t bi = 0u; bi < bn; bi += 1u)
    {
        const uint8_t bk = bks[bi];
        if (bk == WF_TOK_FLOAT) has_flt = true;
        if (bk == WF_TOK_MACRO_IDENT || bk == WF_TOK_OTHER || bk == WF_TOK_PP_EMPTY ||
            bk == WF_TOK_PP_PLACEMARKER || bk == WF_TOK_PP_PASTE || bk == WF_TOK_PP_STR)
        {
            plain = false;
            break;
        }
        if (bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST))
        {
            if (npdeps < 128u) pdeps[npdeps++] = bds[bi];
            else pdep_ovf = true;
        }
        if ((bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST)) &&
            bds[bi] != mac->ident_id && wf_pp_id_is_macro_bit(eng, bds[bi]))
        {
            const uint32_t smid = eng->macro_of_ident[bds[bi]];
            if (smid != 0u && wf_pp_get_macro(eng, smid)->mac_kind == WF_MAC_FUNC && bi + 1u < bn)
            {
                const uint8_t nk = bks[bi + 1u];
                if (nk != WF_TOK_LPAREN && nk != WF_TOK_PP_PARAM &&
                    !((nk == WF_TOK_IDENT || (nk >= WF_TOK_KW_FIRST && nk <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, bds[bi + 1u])))
                {
                    has_uninvoked_func = true;
                    need += 1u;
                    continue;
                }
            }
            uint32_t sub_n = 0u;
            if (smid == 0u || !wf_pp_plain_obj_toks(eng, smid, mac->ident_id, &sub_n, &has_flt))
            {
                plain = false;
                break;
            }
            if (n_sub_mids < 32u) sub_mids[n_sub_mids++] = smid;
            if (eng->macros[smid].mac_kind == WF_MAC_DYNAMIC) has_dyn = true;
            has_sub = true;
            need += sub_n;
        }
        else
        {
            need += 1u;
        }
    }
    if (has_uninvoked_func && has_sub) plain = false;
    const uint32_t mid = mac->ident_id < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[mac->ident_id] : 0u;
    const bool is_d1b_func = (mac->mac_kind == WF_MAC_FUNC && (mac->flags & (BUSTER_WF_MAC_USES_PARAMS | BUSTER_WF_MAC_HAS_PASTE)) == 0u);
    if (plain && has_sub && !has_dyn && (mac->mac_kind == WF_MAC_OBJECT || is_d1b_func) && need <= 64u &&
        eng->pp_tok_used + need <= eng->pp_tok_cap)
    {
        wf_pp_save_flat_deps_cold(eng, mid, sub_mids, n_sub_mids);
        const uint32_t fstart = eng->pp_tok_used;
        uint32_t out_n = fstart;
        for (uint32_t bi = 0u; bi < bn; bi += 1u)
        {
            const uint8_t bk = bks[bi];
            if ((bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST)) &&
                bds[bi] != mac->ident_id && wf_pp_id_is_macro_bit(eng, bds[bi]))
            {
                const uint32_t prev_n = out_n;
                out_n = wf_pp_emit_plain_obj(eng, &eng->macros[eng->macro_of_ident[bds[bi]]], 0u,
                                             eng->pp_tok_kind, eng->pp_tok_data, out_n);
                for (uint32_t fi = prev_n; fi < out_n; fi += 1u)
                {
                    eng->pp_tok_len[fi] = 0u;
                    eng->pp_tok_flags[fi] = bfls[bi] & BUSTER_WF_PP_SPACE;
                    const uint8_t fk = eng->pp_tok_kind[fi];
                    if (fk == WF_TOK_IDENT || (fk >= WF_TOK_KW_FIRST && fk <= WF_TOK_KW_LAST))
                    {
                        if (npdeps < 128u) pdeps[npdeps++] = eng->pp_tok_data[fi];
                        else pdep_ovf = true;
                    }
                }
            }
            else
            {
                eng->pp_tok_kind[out_n] = bk;
                eng->pp_tok_len[out_n] = bls[bi];
                eng->pp_tok_flags[out_n] = bfls[bi] & BUSTER_WF_PP_SPACE;
                eng->pp_tok_data[out_n] = bds[bi];
                out_n += 1u;
            }
        }
        eng->pp_tok_used = out_n;
        if (npdeps == 0u && !pdep_ovf)
        {
            if (mid != 0u && mid < BUSTER_WF_MAX_MACROS) eng->macro_pdep[mid] = 0u;
        }
        else
        {
            wf_pp_save_plan_deps_cold(eng, mid, pdeps, npdeps, pdep_ovf);
        }
        const uint32_t fn = out_n - fstart;
        mac->param_start = fstart;
        mac->cached_gen = mac_gen;
        mac->cached_mode = 5u;
        mac->cached_need = (uint16_t)fn;
        mac->cached_has_flt = has_flt ? BUSTER_WF_CF_FLT : 0u;
        if (mid != 0u && mid < BUSTER_WF_MAX_MACROS && fn <= 64u && mac_gen < 65535u && eng->macro_flat_dep[mid] == 0u)
        {
            eng->mac_fast[mid] = (WfMacFast){
                .fast_tag = is_d1b_func ? 5u : 6u,
                .tok_kind = (uint8_t)(fn | (has_flt ? 0x80u : 0u)),
                .aux = (uint16_t)mac_gen,
                .tok_data = fstart,
            };
        }
    }
    else
    {
        if (plain)
        {
            if (npdeps == 0u && !pdep_ovf)
            {
                if (mid != 0u && mid < BUSTER_WF_MAX_MACROS) eng->macro_pdep[mid] = 0u;
            }
            else
            {
                wf_pp_save_plan_deps_cold(eng, mid, pdeps, npdeps, pdep_ovf);
            }
        }
        else if (mid != 0u && mid < BUSTER_WF_MAX_MACROS)
        {
            eng->macro_pdep[mid] = UINT32_MAX;
        }
        mac->cached_gen = mac_gen;
        mac->cached_mode = plain ? (has_sub ? 2u : 1u) : 3u;
        mac->cached_need = (uint16_t)need;
        mac->cached_has_flt = has_flt ? BUSTER_WF_CF_FLT : 0u;
        if (plain && !has_sub && mid != 0u && mid < BUSTER_WF_MAX_MACROS && bn <= 64u && mac_gen < 65535u)
        {
            if (mac->mac_kind == WF_MAC_FUNC && (mac->flags & (BUSTER_WF_MAC_USES_PARAMS | BUSTER_WF_MAC_HAS_PASTE)) == 0u)
            {
                eng->mac_fast[mid] = (WfMacFast){
                    .fast_tag = 5u,
                    .tok_kind = (uint8_t)(bn | (has_flt ? 0x80u : 0u)),
                    .aux = (uint16_t)mac_gen,
                    .tok_data = bs,
                };
            }
            else if (mac->mac_kind == WF_MAC_OBJECT)
            {
                eng->mac_fast[mid] = (WfMacFast){
                    .fast_tag = 6u,
                    .tok_kind = (uint8_t)(bn | (has_flt ? 0x80u : 0u)),
                    .aux = (uint16_t)mac_gen,
                    .tok_data = bs,
                };
            }
        }
    }
}

typedef struct WfFlatTok WfFlatTok;
struct WfFlatTok
{
    uint8_t kind;
    uint8_t len;
    uint8_t flags;
    uint8_t pad;
    uint16_t hs_mask;
    uint16_t pad2;
    uint32_t data;
};

BUSTER_WF_WARM_FE
static bool wf_pp_flat_fold_paste_cold(
    WfEngine* eng, WfFlatTok* buf, uint32_t n, uint32_t* out_n, bool* out_changed, bool* out_has_rt_paste)
{
    bool result;
    bool done = false;
    uint32_t w = 0u;
    uint32_t r = 0u;
    while (!done && r < n)
    {
        if (r + 1u < n && buf[r + 1u].kind == WF_TOK_PP_PASTE)
        {
            WfFlatTok cur = buf[r];
            r += 1u;
            while (r + 1u < n && buf[r].kind == WF_TOK_PP_PASTE)
            {
                const WfFlatTok rhs = buf[r + 1u];
                r += 2u;
                if (cur.kind == WF_TOK_PP_PLACEMARKER)
                {
                    cur = rhs;
                    *out_changed = true;
                }
                else if (rhs.kind == WF_TOK_PP_PLACEMARKER)
                {
                    *out_changed = true;
                }
                else if (cur.kind != WF_TOK_PP_PARAM && cur.kind != WF_TOK_MACRO_IDENT &&
                         rhs.kind != WF_TOK_PP_PARAM && rhs.kind != WF_TOK_MACRO_IDENT)
                {
                    WfPpTok pl = { .kind = cur.kind, .len = cur.len, .flags = cur.flags, .hs_len = 0u, .data = cur.data, .src_off = eng->cur_src_start, .hs_off = 0u };
                    WfPpTok pr = { .kind = rhs.kind, .len = rhs.len, .flags = rhs.flags, .hs_len = 0u, .data = rhs.data, .src_off = eng->cur_src_start, .hs_off = 0u };
                    const WfPpTok res = wf_pp_paste_pair_cold(eng, &pl, &pr);
                    if (res.kind == WF_TOK_OTHER || res.kind == WF_TOK_PP_NUMBER || res.kind == WF_TOK_STR)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    uint8_t rk = res.kind;
                    if (rk == WF_TOK_MACRO_IDENT) rk = wf_pp_base_kind_for_id(res.data);
                    cur = (WfFlatTok){
                        .kind = rk,
                        .len = res.len,
                        .flags = (uint8_t)(res.flags & BUSTER_WF_PP_SPACE),
                        .pad = 0u,
                        .hs_mask = 0u,
                        .pad2 = 0u,
                        .data = res.data,
                    };
                    *out_changed = true;
                }
                else
                {
                    buf[w++] = cur;
                    buf[w++] = (WfFlatTok){ .kind = WF_TOK_PP_PASTE, .len = 2u, .flags = 0u, .pad = 0u, .hs_mask = 0u, .pad2 = 0u, .data = 0u };
                    cur = rhs;
                    *out_has_rt_paste = true;
                }
            }
            if (!done)
            {
                if (cur.kind != WF_TOK_PP_PLACEMARKER) buf[w++] = cur;
            }
        }
        else
        {
            if (buf[r].kind != WF_TOK_PP_PLACEMARKER && buf[r].kind != WF_TOK_PP_PASTE)
            {
                buf[w++] = buf[r];
            }
            r += 1u;
        }
    }
    if (!done)
    {
        *out_n = w;
        result = true;
    }
    return result;
}

BUSTER_WF_WARM_FE
static bool wf_pp_try_flatten_func_cold(WfEngine* eng, WfMacro* mac, uint32_t mac_gen)
{
    bool result;
    bool done = false;
    if (mac->tok_count == 0u || mac->tok_count > 1024u || mac->param_count > 12u)
    {
        result = false;
    }
    else
    {
        if (wf_pp_mac_has_va_paste(eng, mac))
        {
            result = false;
        }
        else
        {
            WfFlatTok buf_a[1024];
            WfFlatTok buf_b[1024];
            WfFlatTok* cur = buf_a;
            WfFlatTok* nxt = buf_b;

            uint32_t exp_ids[16];
            uint32_t exp_mids[16];
            exp_ids[0] = mac->ident_id;
            exp_mids[0] = mac->ident_id < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[mac->ident_id] : 0u;
            uint32_t nexp = 1u;

            const uint32_t bs0 = mac->tok_start;
            uint32_t n = mac->tok_count;
            bool initial_paste = (mac->flags & BUSTER_WF_MAC_HAS_PASTE) != 0u;
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                const uint8_t bk = eng->pp_tok_kind[bs0 + i];
                const uint8_t bfl = eng->pp_tok_flags[bs0 + i];
                const uint32_t bd = eng->pp_tok_data[bs0 + i];
                if (bk == WF_TOK_PP_PARAM)
                {
                    if (bd >= mac->param_count)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    if ((bfl & BUSTER_WF_PP_PARAM_RAW) != 0u && !initial_paste)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    if (i + 1u < n && eng->pp_tok_kind[bs0 + i + 1u] == WF_TOK_LPAREN)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                }
                cur[i] = (WfFlatTok){
                    .kind = bk,
                    .len = eng->pp_tok_len[bs0 + i],
                    .flags = bfl,
                    .pad = 0u,
                    .hs_mask = 1u,
                    .pad2 = 0u,
                    .data = bd,
                };
            }
            if (!done)
            {
                bool used_param_in_nested_call = false;
                bool any_changed = false;
                bool has_dyn = false;
                bool has_rt_paste = false;
                bool stable = false;

                if (initial_paste)
                {
                    bool p_chg = false;
                    if (!wf_pp_flat_fold_paste_cold(eng, cur, n, &n, &p_chg, &has_rt_paste))
                    {
                        result = false;
                        done = true;
                    }
                    else
                    {
                        if (p_chg) any_changed = true;
                    }
                }
                if (!done)
                {
                    for (uint32_t pass = 0u; !done && pass < 10u; pass += 1u)
                    {
                        uint32_t wn = 0u;
                        bool changed = false;
                        bool deferred_any = false;
                        bool ok = true;

                        for (uint32_t i = 0u; !done && i < n; i += 1u)
                        {
                            const WfFlatTok t = cur[i];
                            const uint8_t bk = t.kind;
                            if (bk == WF_TOK_PP_PARAM || bk == WF_TOK_PP_PASTE)
                            {
                                if (wn >= 1024u) { ok = false; break; }
                                nxt[wn++] = t;
                                continue;
                            }
                            if (bk == WF_TOK_MACRO_IDENT)
                            {
                                if (!has_dyn || wn >= 1024u) { ok = false; break; }
                                nxt[wn++] = t;
                                continue;
                            }
                            if (bk == WF_TOK_OTHER || bk == WF_TOK_PP_EMPTY ||
                                bk == WF_TOK_PP_PLACEMARKER || bk == WF_TOK_PP_STR || bk == WF_TOK_PP_NUMBER)
                            {
                                ok = false;
                                break;
                            }
                            // Never expand a token adjacent to a pending runtime ## paste (C17 6.10.3.3)!
                            const bool adj_paste = has_rt_paste &&
                                                   ((i > 0u && cur[i - 1u].kind == WF_TOK_PP_PASTE) ||
                                                    (i + 1u < n && cur[i + 1u].kind == WF_TOK_PP_PASTE));
                            if (!adj_paste && (bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST)) &&
                                wf_pp_id_is_macro_bit(eng, t.data))
                            {
                                const uint32_t sid = t.data;
                                const uint32_t smid = eng->macro_of_ident[sid];
                                if (smid == 0u) { ok = false; break; }

                                // Exact Prosser hide-set check: if already hidden on this token, emit plain non-expanding token!
                                // Each of the 16 hide-set bits corresponds to one expansion ID.
                                const __mmask16 live_ids = (__mmask16)((1u << nexp) - 1u);
                                const __m512i names = _mm512_maskz_loadu_epi32(live_ids, exp_ids);
                                const uint32_t matches = _mm512_mask_cmpeq_epi32_mask(live_ids, names, _mm512_set1_epi32((int)sid));
                                int32_t slot = matches != 0u ? __builtin_ctz(matches) : -1;
                                if (slot >= 0 && ((t.hs_mask >> (uint32_t)slot) & 1u) != 0u)
                                {
                                    if (slot == 0)
                                    {
                                        if (wn >= 1024u) { ok = false; break; }
                                        nxt[wn++] = t;
                                        continue;
                                    }
                                    ok = false;
                                    break;
                                }

                                const WfMacro* const sm = wf_pp_get_macro(eng, smid);
                                if (sm->mac_kind == WF_MAC_DYNAMIC)
                                {
                                    if (wn >= 1024u) { ok = false; break; }
                                    WfFlatTok dt = t;
                                    dt.kind = WF_TOK_MACRO_IDENT;
                                    nxt[wn++] = dt;
                                    has_dyn = true;
                                    changed = true;
                                    continue;
                                }

                                if (sm->mac_kind == WF_MAC_FUNC)
                                {
                                    if (i + 1u >= n) { ok = false; break; }
                                    const uint8_t nk = cur[i + 1u].kind;
                                    if (nk != WF_TOK_LPAREN)
                                    {
                                        if (nk == WF_TOK_PP_PARAM ||
                                            ((nk == WF_TOK_IDENT || (nk >= WF_TOK_KW_FIRST && nk <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, cur[i + 1u].data)))
                                        {
                                            ok = false;
                                            break;
                                        }
                                        if (wn >= 1024u) { ok = false; break; }
                                        nxt[wn++] = t;
                                        continue;
                                    }
                                    const bool sm_has_paste = (sm->flags & BUSTER_WF_MAC_HAS_PASTE) != 0u;
                                    const bool sm_var = (sm->flags & BUSTER_WF_MAC_VARIADIC) != 0u;
                                    if (wf_pp_mac_has_va_paste(eng, sm) || sm->param_count > 12u || sm->tok_count > 256u)
                                    {
                                        ok = false;
                                        break;
                                    }
                                    const uint32_t sm_fixed = (sm_var && sm->param_count > 0u) ? (uint32_t)(sm->param_count - 1u) : (uint32_t)sm->param_count;

                                    uint32_t sub_s[12];
                                    uint32_t sub_e[12];
                                    uint32_t sub_argc = 0u;
                                    uint32_t dp = 1u;
                                    bool closed = false;
                                    uint32_t ai = i + 2u;
                                    sub_s[0] = ai;
                                    const bool outer_var = (mac->flags & BUSTER_WF_MAC_VARIADIC) != 0u;
                                    const uint32_t outer_va_pid = outer_var && mac->param_count > 0u ? (uint32_t)(mac->param_count - 1u) : UINT32_MAX;
                                    while (ai < n)
                                    {
                                        const uint8_t ak = cur[ai].kind;
                                        if (ak == WF_TOK_LPAREN) dp += 1u;
                                        else if (ak == WF_TOK_RPAREN)
                                        {
                                            dp -= 1u;
                                            if (dp == 0u) { closed = true; break; }
                                        }
                                        else if (ak == WF_TOK_COMMA && dp == 1u && (!sm_var || sub_argc < sm_fixed))
                                        {
                                            if (sub_argc < 12u) sub_e[sub_argc] = ai;
                                            sub_argc += 1u;
                                            if (sub_argc < 12u) sub_s[sub_argc] = ai + 1u;
                                        }
                                        else if (outer_var && ak == WF_TOK_PP_PARAM && cur[ai].data == outer_va_pid &&
                                                 dp == 1u && !(sm_var && sub_argc >= sm_fixed))
                                        {
                                            // Outer __VA_ARGS__ may expand to multiple comma-separated args at runtime!
                                            ok = false;
                                            break;
                                        }
                                        ai += 1u;
                                    }
                                    if (!ok || !closed) { ok = false; break; }
                                    if (sub_argc < 12u) sub_e[sub_argc] = ai;
                                    uint32_t total_sub = sub_argc + 1u;
                                    bool arity_ok = false;
                                    if (sm_var)
                                    {
                                        if (sm->param_count == 1u) arity_ok = true;
                                        else if (total_sub == sm->param_count) arity_ok = true;
                                        else if (total_sub == sm_fixed)
                                        {
                                            sub_s[sm_fixed] = ai;
                                            sub_e[sm_fixed] = ai;
                                            arity_ok = true;
                                        }
                                    }
                                    else if (sm->param_count == 0u)
                                    {
                                        arity_ok = (sub_argc == 0u && ai == i + 2u);
                                    }
                                    else
                                    {
                                        arity_ok = (total_sub == sm->param_count);
                                    }
                                    if (!arity_ok) { ok = false; break; }

                                    const uint32_t sbs = sm->tok_start;
                                    const uint32_t sbn = sm->tok_count;
                                    // C17 6.10.3.1: classify raw vs non-raw params of sm and prescan non-raw args first!
                                    uint16_t sm_raw_pmask = 0u;
                                    uint16_t sm_nonraw_pmask = 0u;
                                    for (uint32_t sbi = 0u; !done && sbi < sbn; sbi += 64u)
                                    {
                                        const __mmask64 live = sbn - sbi >= 64u ? UINT64_MAX : (UINT64_C(1) << (sbn - sbi)) - 1u;
                                        const __m512i k = _mm512_maskz_loadu_epi8(live, eng->pp_tok_kind + sbs + sbi);
                                        uint64_t args = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_PP_PARAM));
                                        while (args != 0u)
                                        {
                                            const uint32_t idx = sbs + sbi + (uint32_t)__builtin_ctzll(args);
                                            const uint32_t pid = eng->pp_tok_data[idx];
                                            if (pid >= sm->param_count)
                                            {
                                                result = false;
                                                done = true;
                                                break;
                                            }
                                            if ((eng->pp_tok_flags[idx] & (BUSTER_WF_PP_PARAM_RAW | BUSTER_WF_PP_PARAM_STR)) != 0u)
                                            {
                                                sm_raw_pmask |= (uint16_t)(1u << pid);
                                            }
                                            else
                                            {
                                                sm_nonraw_pmask |= (uint16_t)(1u << pid);
                                            }
                                            args &= args - 1u;
                                        }
                                    }
                                    if (!done)
                                    {
                                        bool arg_needs_prescan = false;
                                        for (uint32_t p = 0u; p < sm->param_count && !arg_needs_prescan; p += 1u)
                                        {
                                            if (((sm_nonraw_pmask >> p) & 1u) == 0u) continue;
                                            const uint32_t as = sub_s[p];
                                            const uint32_t ae = sub_e[p];
                                            for (uint32_t k = as; k < ae; k += 1u)
                                            {
                                                const WfFlatTok at = cur[k];
                                                if ((at.kind == WF_TOK_IDENT || (at.kind >= WF_TOK_KW_FIRST && at.kind <= WF_TOK_KW_LAST)) &&
                                                    wf_pp_id_is_macro_bit(eng, at.data))
                                                {
                                                    const bool a_hidden = _mm512_mask_cmpeq_epi32_mask(live_ids & at.hs_mask, names, _mm512_set1_epi32((int)at.data)) != 0u;
                                                    if (a_hidden) continue;
                                                    const uint32_t amid = eng->macro_of_ident[at.data];
                                                    if (amid == 0u) continue;
                                                    const WfMacro* const am = wf_pp_get_macro(eng, amid);
                                                    if (am->mac_kind == WF_MAC_FUNC)
                                                    {
                                                        if (k + 1u < ae && cur[k + 1u].kind == WF_TOK_LPAREN)
                                                        {
                                                            arg_needs_prescan = true;
                                                            break;
                                                        }
                                                        if (k + 1u < ae &&
                                                            (cur[k + 1u].kind == WF_TOK_PP_PARAM ||
                                                             ((cur[k + 1u].kind == WF_TOK_IDENT || (cur[k + 1u].kind >= WF_TOK_KW_FIRST && cur[k + 1u].kind <= WF_TOK_KW_LAST)) &&
                                                              wf_pp_id_is_macro_bit(eng, cur[k + 1u].data))))
                                                        {
                                                            ok = false;
                                                            break;
                                                        }
                                                    }
                                                    else
                                                    {
                                                        arg_needs_prescan = true;
                                                        break;
                                                    }
                                                }
                                            }
                                        }
                                        if (!ok) break;
                                        if (arg_needs_prescan)
                                        {
                                            if (sm_var && sm->param_count > 1u) { ok = false; break; }
                                            if (sm_raw_pmask != 0u)
                                            {
                                                bool raw_has_mac = false;
                                                for (uint32_t p = 0u; p < sm->param_count && !raw_has_mac; p += 1u)
                                                {
                                                    if (((sm_raw_pmask >> p) & 1u) == 0u) continue;
                                                    for (uint32_t k = sub_s[p]; k < sub_e[p]; k += 1u)
                                                    {
                                                        const WfFlatTok at = cur[k];
                                                        if ((at.kind == WF_TOK_IDENT || (at.kind >= WF_TOK_KW_FIRST && at.kind <= WF_TOK_KW_LAST)) &&
                                                            wf_pp_id_is_macro_bit(eng, at.data))
                                                        {
                                                            raw_has_mac = true;
                                                            break;
                                                        }
                                                    }
                                                }
                                                if (raw_has_mac) { ok = false; break; }
                                            }
                                            if (wn + 2u > 1024u) { ok = false; break; }
                                            nxt[wn++] = t;
                                            nxt[wn++] = cur[i + 1u];
                                            deferred_any = true;
                                            i += 1u;
                                            continue;
                                        }

                                        if (slot < 0)
                                        {
                                            if (nexp >= 16u) { ok = false; break; }
                                            slot = (int32_t)nexp;
                                            exp_ids[nexp] = sid;
                                            exp_mids[nexp] = smid;
                                            nexp += 1u;
                                        }
                                        const uint16_t nhs = (uint16_t)(t.hs_mask | (uint16_t)(1u << (uint32_t)slot));

                                        WfFlatTok sub_buf[1024];
                                        uint32_t sub_wn = 0u;
                                        for (uint32_t sbi = 0u; sbi < sbn; sbi += 1u)
                                        {
                                            const uint8_t sbk = eng->pp_tok_kind[sbs + sbi];
                                            const uint8_t sbfl = eng->pp_tok_flags[sbs + sbi];
                                            const uint32_t sbd = eng->pp_tok_data[sbs + sbi];
                                            if (sbk == WF_TOK_PP_PARAM)
                                            {
                                                if ((sbfl & BUSTER_WF_PP_PARAM_STR) != 0u || sbd >= sm->param_count)
                                                {
                                                    ok = false;
                                                    break;
                                                }
                                                const bool is_raw_p = (sbfl & BUSTER_WF_PP_PARAM_RAW) != 0u;
                                                const uint32_t as = sub_s[sbd];
                                                const uint32_t ae = sub_e[sbd];
                                                if (as == ae)
                                                {
                                                    if (is_raw_p)
                                                    {
                                                        if (sub_wn >= 1024u) { ok = false; break; }
                                                        sub_buf[sub_wn++] = (WfFlatTok){ .kind = WF_TOK_PP_PLACEMARKER, .len = 0u, .flags = 0u, .pad = 0u, .hs_mask = 0u, .pad2 = 0u, .data = 0u };
                                                    }
                                                    continue;
                                                }
                                                for (uint32_t k = as; k < ae; k += 1u)
                                                {
                                                    if (sub_wn >= 1024u) { ok = false; break; }
                                                    WfFlatTok at = cur[k];
                                                    if (at.kind == WF_TOK_PP_PARAM)
                                                    {
                                                        if ((at.flags & BUSTER_WF_PP_PARAM_STR) != 0u) { ok = false; break; }
                                                        used_param_in_nested_call = true;
                                                    }
                                                    at.hs_mask = (uint16_t)(at.hs_mask | nhs);
                                                    sub_buf[sub_wn++] = at;
                                                }
                                                if (!ok) break;
                                            }
                                            else
                                            {
                                                if (sub_wn >= 1024u) { ok = false; break; }
                                                sub_buf[sub_wn++] = (WfFlatTok){
                                                    .kind = sbk,
                                                    .len = eng->pp_tok_len[sbs + sbi],
                                                    .flags = (uint8_t)(sbfl & BUSTER_WF_PP_SPACE),
                                                    .pad = 0u,
                                                    .hs_mask = nhs,
                                                    .pad2 = 0u,
                                                    .data = sbd,
                                                };
                                            }
                                        }
                                        if (!ok) break;
                                        if (sm_has_paste)
                                        {
                                            bool p_chg = false;
                                            if (!wf_pp_flat_fold_paste_cold(eng, sub_buf, sub_wn, &sub_wn, &p_chg, &has_rt_paste))
                                            {
                                                ok = false;
                                                break;
                                            }
                                        }
                                        if (wn + sub_wn > 1024u) { ok = false; break; }
                                        for (uint32_t k = 0u; k < sub_wn; k += 1u) nxt[wn++] = sub_buf[k];
                                        i = ai;
                                        changed = true;
                                        continue;
                                    }
                                }

                                if (slot < 0)
                                {
                                    if (nexp >= 16u) { ok = false; break; }
                                    slot = (int32_t)nexp;
                                    exp_ids[nexp] = sid;
                                    exp_mids[nexp] = smid;
                                    nexp += 1u;
                                }
                                const uint16_t nhs = (uint16_t)(t.hs_mask | (uint16_t)(1u << (uint32_t)slot));
                                if (sm->mac_kind == WF_MAC_EMPTY)
                                {
                                    changed = true;
                                    continue;
                                }
                                if (sm->mac_kind == WF_MAC_SINGLE)
                                {
                                    const uint8_t sk = sm->single_kind;
                                    if (sk == WF_TOK_MACRO_IDENT || sk == WF_TOK_OTHER || sk == WF_TOK_PP_EMPTY ||
                                        sk == WF_TOK_PP_PLACEMARKER || sk == WF_TOK_PP_NUMBER)
                                    {
                                        ok = false;
                                        break;
                                    }
                                    if (wn >= 1024u) { ok = false; break; }
                                    nxt[wn++] = (WfFlatTok){
                                        .kind = sk,
                                        .len = sm->single_len,
                                        .flags = (uint8_t)(t.flags & BUSTER_WF_PP_SPACE),
                                        .pad = 0u,
                                        .hs_mask = nhs,
                                        .pad2 = 0u,
                                        .data = sm->single_data,
                                    };
                                    changed = true;
                                    continue;
                                }
                                if (sm->mac_kind == WF_MAC_OBJECT &&
                                    ((sm->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u ? (sm->tok_count <= 1024u) : (sm->tok_count <= 64u)))
                                {
                                    const uint32_t sbs = sm->tok_start;
                                    const uint32_t sbn = sm->tok_count;
                                    if ((sm->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u)
                                    {
                                        if (wn + sbn > 1024u) { ok = false; break; }
                                        for (uint32_t sbi = 0u; sbi < sbn; sbi += 1u)
                                        {
                                            nxt[wn++] = (WfFlatTok){
                                                .kind = eng->pp_tok_kind[sbs + sbi],
                                                .len = eng->pp_tok_len[sbs + sbi],
                                                .flags = (uint8_t)(eng->pp_tok_flags[sbs + sbi] & BUSTER_WF_PP_SPACE),
                                                .pad = 0u,
                                                .hs_mask = nhs,
                                                .pad2 = 0u,
                                                .data = eng->pp_tok_data[sbs + sbi],
                                            };
                                        }
                                    }
                                    else
                                    {
                                        WfFlatTok ob[64];
                                        for (uint32_t sbi = 0u; sbi < sbn; sbi += 1u)
                                        {
                                            ob[sbi] = (WfFlatTok){
                                                .kind = eng->pp_tok_kind[sbs + sbi],
                                                .len = eng->pp_tok_len[sbs + sbi],
                                                .flags = (uint8_t)(eng->pp_tok_flags[sbs + sbi] & BUSTER_WF_PP_SPACE),
                                                .pad = 0u,
                                                .hs_mask = nhs,
                                                .pad2 = 0u,
                                                .data = eng->pp_tok_data[sbs + sbi],
                                            };
                                        }
                                        uint32_t ob_n = sbn;
                                        bool p_chg = false;
                                        if (!wf_pp_flat_fold_paste_cold(eng, ob, sbn, &ob_n, &p_chg, &has_rt_paste))
                                        {
                                            ok = false;
                                            break;
                                        }
                                        if (wn + ob_n > 1024u) { ok = false; break; }
                                        for (uint32_t sbi = 0u; sbi < ob_n; sbi += 1u) nxt[wn++] = ob[sbi];
                                    }
                                    changed = true;
                                    continue;
                                }
                                ok = false;
                                break;
                            }
                            if (wn >= 1024u) { ok = false; break; }
                            nxt[wn++] = t;
                        }
                        if (!done)
                        {
                            if (!ok)
                            {
                                result = false;
                                done = true;
                                break;
                            }
                            if (!changed)
                            {
                                if (deferred_any)
                                {
                                    result = false;
                                    done = true;
                                    break;
                                }
                                stable = true;
                                break;
                            }
                            any_changed = true;
                            WfFlatTok* const tmp = cur;
                            cur = nxt;
                            nxt = tmp;
                            n = wn;
                        }
                    }
                    if (!done)
                    {
                        if (!stable || (!any_changed && !has_rt_paste))
                        {
                            result = false;
                        }
                        else
                        {
                            const uint32_t self_mid = mac->ident_id < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[mac->ident_id] : 0u;
                            uint32_t pdeps[128];
                            uint32_t npdeps = 0u;
                            bool pdep_ovf = false;
                            for (uint32_t ei = 1u; ei < nexp; ei += 1u)
                            {
                                if (npdeps < 128u) pdeps[npdeps++] = exp_ids[ei];
                                else pdep_ovf = true;
                            }
                            for (uint32_t i = 0u; i < mac->tok_count && !pdep_ovf; i += 1u)
                            {
                                const uint8_t rk = eng->pp_tok_kind[bs0 + i];
                                if (rk == WF_TOK_IDENT || rk == WF_TOK_MACRO_IDENT || (rk >= WF_TOK_KW_FIRST && rk <= WF_TOK_KW_LAST))
                                {
                                    if (npdeps < 128u) pdeps[npdeps++] = eng->pp_tok_data[bs0 + i];
                                    else pdep_ovf = true;
                                }
                            }
                            if (n == 0u)
                            {
                                wf_pp_save_flat_deps_cold(eng, self_mid, nexp > 1u ? exp_mids + 1u : NULL, nexp > 1u ? nexp - 1u : 0u);
                                wf_pp_save_plan_deps_cold(eng, self_mid, pdeps, npdeps, pdep_ovf);
                                mac->cached_gen = mac_gen;
                                mac->cached_mode = 4u;
                                mac->cached_need = 0u;
                                mac->cached_has_flt = 0u;
                                mac->cached_pad = 0u;
                                result = true;
                            }
                            else
                            {
                                uint32_t fixed_need = 0u;
                                uint32_t param_uses = 0u;
                                bool has_flt = false;
                                bool has_str = false;
                                bool actual_rt_paste = false;
                                for (uint32_t i = 0u; i < n; i += 1u)
                                {
                                    const uint8_t bk = cur[i].kind;
                                    if (bk == WF_TOK_FLOAT) has_flt = true;
                                    if (bk == WF_TOK_IDENT || bk == WF_TOK_MACRO_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST))
                                    {
                                        if (npdeps < 128u) pdeps[npdeps++] = cur[i].data;
                                        else pdep_ovf = true;
                                    }
                                    if (bk == WF_TOK_PP_PASTE)
                                    {
                                        actual_rt_paste = true;
                                        fixed_need += 1u;
                                    }
                                    else if (bk == WF_TOK_PP_PARAM)
                                    {
                                        if ((cur[i].flags & BUSTER_WF_PP_PARAM_STR) != 0u) { has_str = true; fixed_need += 1u; }
                                        else param_uses += 1u;
                                    }
                                    else
                                    {
                                        fixed_need += 1u;
                                    }
                                }
                                // Reject only if final token is an active non-hidden WF_MAC_FUNC that could combine with a following `(`.
                                if (n > 0u)
                                {
                                    const uint8_t lk = cur[n - 1u].kind;
                                    if ((lk == WF_TOK_IDENT || (lk >= WF_TOK_KW_FIRST && lk <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, cur[n - 1u].data))
                                    {
                                        const uint32_t lid = cur[n - 1u].data;
                                        bool hidden = false;
                                        for (uint32_t ei = 0u; ei < nexp; ei += 1u)
                                        {
                                            if (exp_ids[ei] == lid && ((cur[n - 1u].hs_mask >> ei) & 1u) != 0u) { hidden = true; break; }
                                        }
                                        if (!hidden)
                                        {
                                            const uint32_t lmid = eng->macro_of_ident[lid];
                                            const WfMacro* const lmac = lmid != 0u ? wf_pp_get_macro(eng, lmid) : NULL;
                                            if (lmac != NULL && lmac->mac_kind == WF_MAC_FUNC)
                                            {
                                                result = false;
                                                done = true;
                                            }
                                        }
                                    }
                                }
                                if (!done)
                                {
                                    if (param_uses >= 255u || eng->pp_tok_used + n > eng->pp_tok_cap)
                                    {
                                        result = false;
                                    }
                                    else
                                    {
                                        wf_pp_save_flat_deps_cold(eng, self_mid, nexp > 1u ? exp_mids + 1u : NULL, nexp > 1u ? nexp - 1u : 0u);
                                        wf_pp_save_plan_deps_cold(eng, self_mid, pdeps, npdeps, pdep_ovf);
                                        const uint32_t fstart = eng->pp_tok_used;
                                        for (uint32_t i = 0u; i < n; i += 1u)
                                        {
                                            eng->pp_tok_kind[fstart + i] = cur[i].kind;
                                            eng->pp_tok_len[fstart + i] = cur[i].len;
                                            eng->pp_tok_flags[fstart + i] = cur[i].flags;
                                            eng->pp_tok_data[fstart + i] = cur[i].data;
                                        }
                                        eng->pp_tok_used = fstart + n;
                                        mac->param_start = fstart;
                                        mac->cached_gen = mac_gen;
                                        mac->cached_mode = actual_rt_paste ? 9u : (used_param_in_nested_call ? 8u : 7u);
                                        mac->cached_need = (uint16_t)fixed_need;
                                        mac->cached_has_flt = (uint8_t)((has_flt ? BUSTER_WF_CF_FLT : 0u) |
                                                                        (has_dyn ? BUSTER_WF_CF_DYN : 0u) |
                                                                        (actual_rt_paste ? BUSTER_WF_CF_PASTE : 0u) |
                                                                        (has_str ? BUSTER_WF_CF_STR : 0u));
                                        mac->cached_pad = (uint8_t)param_uses;
                                        result = true;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_FE
static void wf_pp_classify_func_d2_cold(WfEngine* eng, WfMacro* mac, uint32_t mac_gen, bool allow_flatten)
{
    bool done = false;
    const uint32_t bs = mac->tok_start;
    const uint32_t bn = mac->tok_count;
    const uint8_t* const bks = eng->pp_tok_kind + bs;
    const uint8_t* const bfls = eng->pp_tok_flags + bs;
    const uint32_t* const bds = eng->pp_tok_data + bs;
    const uint32_t self_mid = mac->ident_id < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[mac->ident_id] : 0u;

    // Detect wrapper around an empty function-like macro (e.g. `#define yytestcase(X) testcase(X)` -> empty!).
    if ((mac->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u &&
        bn >= 3u && bks[0] == WF_TOK_IDENT && bks[1] == WF_TOK_LPAREN && bks[bn - 1u] == WF_TOK_RPAREN &&
        bds[0] != mac->ident_id && wf_pp_id_is_macro_bit(eng, bds[0]))
    {
        const uint32_t cmid = eng->macro_of_ident[bds[0]];
        const WfMacro* const cmac = cmid != 0u ? wf_pp_get_macro(eng, cmid) : NULL;
        if (cmac != NULL && cmac->mac_kind == WF_MAC_FUNC && cmac->tok_count == 0u)
        {
            uint32_t dp = 1u;
            bool ok_wrap = true;
            uint32_t wdeps[32];
            uint32_t nwdeps = 0u;
            bool wdep_ovf = false;
            wdeps[nwdeps++] = bds[0];
            for (uint32_t bi = 2u; bi < bn; bi += 1u)
            {
                const uint8_t bk = bks[bi];
                if (bk == WF_TOK_LPAREN) dp += 1u;
                else if (bk == WF_TOK_RPAREN)
                {
                    dp -= 1u;
                    if (dp == 0u && bi + 1u != bn) { ok_wrap = false; break; }
                }
                else if (bk == WF_TOK_PP_PARAM)
                {
                    if ((bfls[bi] & (BUSTER_WF_PP_PARAM_RAW | BUSTER_WF_PP_PARAM_STR)) != 0u || bds[bi] >= mac->param_count)
                    {
                        ok_wrap = false;
                        break;
                    }
                }
                else if (bk == WF_TOK_MACRO_IDENT || bk == WF_TOK_PP_PASTE || bk == WF_TOK_PP_STR ||
                         ((bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, bds[bi])))
                {
                    ok_wrap = false;
                    break;
                }
                else if (bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST))
                {
                    if (nwdeps < 32u) wdeps[nwdeps++] = bds[bi];
                    else wdep_ovf = true;
                }
            }
            if (ok_wrap && dp == 0u)
            {
                wf_pp_save_flat_deps_cold(eng, self_mid, &cmid, 1u);
                wf_pp_save_plan_deps_cold(eng, self_mid, wdeps, nwdeps, wdep_ovf);
                mac->cached_gen = mac_gen;
                mac->cached_mode = 4u;
                mac->cached_need = 0u;
                mac->cached_has_flt = 0u;
                mac->cached_pad = 0u;
                done = true;
            }
        }
    }
    if (!done)
    {
        bool plain = (mac->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u;
        bool has_sub = false;
        bool has_dyn = false;
        bool has_flt = false;
        bool has_str = false;
        uint32_t fixed_need = 0u;
        uint32_t param_uses = 0u;
        uint32_t pdeps[128];
        uint32_t npdeps = 0u;
        bool pdep_ovf = false;
        for (uint32_t bi = 0u; plain && bi < bn; bi += 1u)
        {
            const uint8_t bk = bks[bi];
            if (bk == WF_TOK_PP_PARAM)
            {
                const uint32_t pi = bds[bi];
                if ((bfls[bi] & BUSTER_WF_PP_PARAM_RAW) != 0u || pi >= mac->param_count)
                {
                    plain = false;
                    break;
                }
                if ((bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
                {
                    has_str = true;
                    fixed_need += 1u;
                }
                else
                {
                    param_uses += 1u;
                }
            }
            else
            {
                if (bk == WF_TOK_FLOAT) has_flt = true;
                if (bk == WF_TOK_MACRO_IDENT || bk == WF_TOK_OTHER || bk == WF_TOK_PP_EMPTY ||
                    bk == WF_TOK_PP_PLACEMARKER || bk == WF_TOK_PP_PASTE || bk == WF_TOK_PP_STR || bk == WF_TOK_PP_NUMBER)
                {
                    plain = false;
                    break;
                }
                if (bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST))
                {
                    if (npdeps < 128u) pdeps[npdeps++] = bds[bi];
                    else pdep_ovf = true;
                }
                if ((bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST)) &&
                    bds[bi] != mac->ident_id && wf_pp_id_is_macro_bit(eng, bds[bi]))
                {
                    const uint32_t smid = eng->macro_of_ident[bds[bi]];
                    uint32_t sub_n = 0u;
                    if (smid == 0u || !wf_pp_plain_obj_toks(eng, smid, mac->ident_id, &sub_n, &has_flt))
                    {
                        plain = false;
                        break;
                    }
                    if (eng->macros[smid].mac_kind == WF_MAC_DYNAMIC) has_dyn = true;
                    has_sub = true;
                    fixed_need += sub_n;
                }
                else
                {
                    fixed_need += 1u;
                }
            }
        }
        if (!(!plain || (has_sub && !has_dyn)) || !allow_flatten || !wf_pp_try_flatten_func_cold(eng, mac, mac_gen))
        {
            if (!plain)
            {
                if (self_mid != 0u && self_mid < BUSTER_WF_MAX_MACROS) eng->macro_pdep[self_mid] = UINT32_MAX;
                mac->cached_gen = mac_gen;
                mac->cached_mode = 3u;
                mac->cached_need = 0u;
                mac->cached_has_flt = 0u;
                mac->cached_pad = 0u;
            }
            else
            {
                if (npdeps == 0u && !pdep_ovf)
                {
                    if (self_mid != 0u && self_mid < BUSTER_WF_MAX_MACROS) eng->macro_pdep[self_mid] = 0u;
                }
                else
                {
                    wf_pp_save_plan_deps_cold(eng, self_mid, pdeps, npdeps, pdep_ovf);
                }
                mac->cached_gen = mac_gen;
                mac->cached_mode = has_sub ? 2u : 1u;
                mac->cached_need = (uint16_t)fixed_need;
                mac->cached_has_flt = (uint8_t)((has_flt ? BUSTER_WF_CF_FLT : 0u) |
                                                (has_dyn ? BUSTER_WF_CF_DYN : 0u) |
                                                (has_str ? BUSTER_WF_CF_STR : 0u));
                mac->cached_pad = (uint8_t)(param_uses < 255u ? param_uses : 255u);
            }
        }
    }
}

BUSTER_WF_WARM_FE
static uint32_t wf_pp_expand_tile_phase2_cold(
    WfEngine* eng, uint32_t start_count, uint32_t split_w, uint32_t r_in, bool is_eof);

BUSTER_WF_HOT_FE
static uint32_t wf_pp_expand_tile_slow_cold(WfEngine* eng, uint32_t start_count, uint32_t first_mac, bool is_eof)
{
    uint32_t result;
    if (__builtin_expect(eng->pp_baked_lazy, 0)) wf_materialize_baked_pp_cold(eng);
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    uint8_t* const kinds = tile->kind;
    uint32_t* const datas = tile->data;
    const uint32_t mac_gen = eng->pp_macro_gen;

    // Phase 1+: 64-wide AVX-512 in-place register VPCOMPRESSB/VPCOMPRESSD compaction + slack-aware in-place expansion!
    const __m512i vmac64 = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
    uint32_t split_w = first_mac;
    uint32_t r_in = first_mac;
    while (r_in < count)
    {
        if (__builtin_expect(r_in + 64u <= count, 1))
        {
            const __m512i vk0 = _mm512_loadu_si512((const void*)(kinds + r_in));
            uint64_t m_mac = (uint64_t)_mm512_cmpeq_epi8_mask(vk0, vmac64);
            if (m_mac == 0u)
            {
                if (split_w < r_in)
                {
                    const __m512i vd0 = _mm512_loadu_si512((const void*)(datas + r_in));
                    const __m512i vd1 = _mm512_loadu_si512((const void*)(datas + r_in + 16u));
                    const __m512i vd2 = _mm512_loadu_si512((const void*)(datas + r_in + 32u));
                    const __m512i vd3 = _mm512_loadu_si512((const void*)(datas + r_in + 48u));
                    _mm512_storeu_si512((void*)(kinds + split_w), vk0);
                    _mm512_storeu_si512((void*)(datas + split_w), vd0);
                    _mm512_storeu_si512((void*)(datas + split_w + 16u), vd1);
                    _mm512_storeu_si512((void*)(datas + split_w + 32u), vd2);
                    _mm512_storeu_si512((void*)(datas + split_w + 48u), vd3);
                }
                split_w += 64u;
                r_in += 64u;
                continue;
            }

            uint64_t keep = ~UINT64_C(0);
            uint32_t stop_b = 64u;
            uint32_t skip_to = 0u;
            while (m_mac != 0u)
            {
                const uint32_t b = (uint32_t)__builtin_ctzll(m_mac);
                m_mac &= m_mac - 1u;
                if (((keep >> b) & 1u) == 0u) continue;
                const uint32_t pos = r_in + b;
                const uint32_t mid = eng->macro_of_ident[datas[pos]];
                if (mid == 0u)
                {
                    kinds[pos] = WF_TOK_IDENT;
                    continue;
                }
                WfMacro* const mac = wf_pp_get_macro(eng, mid);
                if (mac->mac_kind <= WF_MAC_SINGLE)
                {
                    const WfMacro* const term = wf_pp_resolve_single_fast(eng, mac);
                    if (term != NULL)
                    {
                        if (term->mac_kind == WF_MAC_EMPTY)
                        {
                            wf_census_mac_stop(eng, WF_CMAC_EMPTY, 0u);
                            keep &= ~(UINT64_C(1) << b);
                        }
                        else
                        {
                            wf_census_mac_stop(eng, WF_CMAC_SINGLE, 1u);
                            kinds[pos] = term->single_kind;
                            datas[pos] = term->single_data;
                            if (__builtin_expect(term->single_kind == WF_TOK_FLOAT, 0)) tile->saw_float = true;
                        }
                        continue;
                    }
                }
                if ((mac->mac_kind == WF_MAC_OBJECT || mac->mac_kind == WF_MAC_SINGLE) &&
                    mac->cached_mode == 5u && mac->cached_need <= 1u && wf_pp_plan_valid(eng, mid, mac, mac_gen))
                {
                    wf_pp_replay_flat_deps(eng, mid);
                    wf_census_mac_stop(eng, WF_CMAC_OBJ_FLAT, (uint32_t)mac->cached_need);
                    if (mac->cached_need == 0u)
                    {
                        keep &= ~(UINT64_C(1) << b);
                    }
                    else
                    {
                        const uint32_t fs = mac->param_start;
                        kinds[pos] = eng->pp_tok_kind[fs];
                        datas[pos] = eng->pp_tok_data[fs];
                        if (__builtin_expect((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u, 0)) tile->saw_float = true;
                    }
                    continue;
                }
                if (mac->mac_kind == WF_MAC_FUNC)
                {
                    if (pos + 1u == count)
                    {
                        stop_b = b;
                        break;
                    }
                    const uint8_t nk = kinds[pos + 1u];
                    if (nk != WF_TOK_LPAREN && nk != WF_TOK_MACRO_IDENT)
                    {
                        kinds[pos] = wf_pp_base_kind_for_id(mac->ident_id);
                        continue;
                    }
                    if (mac->tok_count == 0u && nk == WF_TOK_LPAREN)
                    {
                        bool closed = false;
                        const uint32_t after = wf_pp_skip_balanced_parens(kinds, pos + 1u, count, &closed);
                        if (!closed)
                        {
                            stop_b = b;
                            break;
                        }
                        wf_census_mac_stop(eng, WF_CMAC_FUNC_EMPTY, 0u);
                        if (after <= r_in + 64u)
                        {
                            const uint32_t eb = after - r_in;
                            const uint64_t hi_m = (eb == 64u) ? ~UINT64_C(0) : ((UINT64_C(1) << eb) - 1u);
                            const uint64_t lo_m = (UINT64_C(1) << b) - 1u;
                            keep &= ~(hi_m ^ lo_m);
                            continue;
                        }
                        keep &= (UINT64_C(1) << b) - 1u;
                        skip_to = after;
                        break;
                    }
                }
                stop_b = b;
                break;
            }

            const uint64_t pm = (stop_b == 64u) ? keep : (keep & ((UINT64_C(1) << stop_b) - 1u));
            if (pm == ~UINT64_C(0))
            {
                if (split_w < r_in)
                {
                    const __m512i vk = _mm512_loadu_si512((const void*)(kinds + r_in));
                    const __m512i vd0 = _mm512_loadu_si512((const void*)(datas + r_in));
                    const __m512i vd1 = _mm512_loadu_si512((const void*)(datas + r_in + 16u));
                    const __m512i vd2 = _mm512_loadu_si512((const void*)(datas + r_in + 32u));
                    const __m512i vd3 = _mm512_loadu_si512((const void*)(datas + r_in + 48u));
                    _mm512_storeu_si512((void*)(kinds + split_w), vk);
                    _mm512_storeu_si512((void*)(datas + split_w), vd0);
                    _mm512_storeu_si512((void*)(datas + split_w + 16u), vd1);
                    _mm512_storeu_si512((void*)(datas + split_w + 32u), vd2);
                    _mm512_storeu_si512((void*)(datas + split_w + 48u), vd3);
                }
                split_w += 64u;
                r_in += 64u;
                continue;
            }

            if (pm != 0u)
            {
                if (stop_b <= 8u && pm == ((UINT64_C(1) << stop_b) - 1u))
                {
                    if (split_w < r_in)
                    {
                        for (uint32_t ci = 0u; ci < stop_b; ci += 1u)
                        {
                            kinds[split_w + ci] = kinds[r_in + ci];
                            datas[split_w + ci] = datas[r_in + ci];
                        }
                    }
                    split_w += stop_b;
                }
                else if (split_w == r_in && stop_b < 64u && pm == ((UINT64_C(1) << stop_b) - 1u))
                {
                    split_w += stop_b;
                }
                else
                {
                    // Register VPCOMPRESSB_Z + lazy quarter VPCOMPRESSD_Z; UNMASKED ZMM stores whenever safe!
                    const __m512i vk = _mm512_loadu_si512((const void*)(kinds + r_in));
                    const uint32_t nkeep = (uint32_t)__builtin_popcountll(pm);
                    const __m512i ck = _mm512_maskz_compress_epi8((__mmask64)pm, vk);
                    const __mmask16 qm0 = (__mmask16)pm;
                    const __mmask16 qm1 = (__mmask16)(pm >> 16);
                    const __mmask16 qm2 = (__mmask16)(pm >> 32);
                    const __mmask16 qm3 = (__mmask16)(pm >> 48);
                    if (__builtin_expect(stop_b == 64u || split_w + 64u <= r_in + stop_b, 1))
                    {
                        _mm512_storeu_si512((void*)(kinds + split_w), ck);
                        uint32_t wp = split_w;
                        if (qm0 != 0u)
                        {
                            const __m512i vd0 = _mm512_loadu_si512((const void*)(datas + r_in));
                            _mm512_storeu_si512((void*)(datas + wp), _mm512_maskz_compress_epi32(qm0, vd0));
                            wp += (uint32_t)__builtin_popcount((uint32_t)qm0);
                        }
                        if (qm1 != 0u)
                        {
                            const __m512i vd1 = _mm512_loadu_si512((const void*)(datas + r_in + 16u));
                            _mm512_storeu_si512((void*)(datas + wp), _mm512_maskz_compress_epi32(qm1, vd1));
                            wp += (uint32_t)__builtin_popcount((uint32_t)qm1);
                        }
                        if (qm2 != 0u)
                        {
                            const __m512i vd2 = _mm512_loadu_si512((const void*)(datas + r_in + 32u));
                            _mm512_storeu_si512((void*)(datas + wp), _mm512_maskz_compress_epi32(qm2, vd2));
                            wp += (uint32_t)__builtin_popcount((uint32_t)qm2);
                        }
                        if (qm3 != 0u)
                        {
                            const __m512i vd3 = _mm512_loadu_si512((const void*)(datas + r_in + 48u));
                            _mm512_storeu_si512((void*)(datas + wp), _mm512_maskz_compress_epi32(qm3, vd3));
                        }
                    }
                    else
                    {
                        const __mmask64 km_all = nkeep == 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << nkeep) - 1u));
                        _mm512_mask_storeu_epi8(kinds + split_w, km_all, ck);
                        uint32_t wp = split_w;
                        if (qm0 != 0u)
                        {
                            const __m512i vd0 = _mm512_loadu_si512((const void*)(datas + r_in));
                            const uint32_t qc = (uint32_t)__builtin_popcount((uint32_t)qm0);
                            _mm512_mask_storeu_epi32(datas + wp, (__mmask16)((1u << qc) - 1u), _mm512_maskz_compress_epi32(qm0, vd0));
                            wp += qc;
                        }
                        if (qm1 != 0u)
                        {
                            const __m512i vd1 = _mm512_loadu_si512((const void*)(datas + r_in + 16u));
                            const uint32_t qc = (uint32_t)__builtin_popcount((uint32_t)qm1);
                            _mm512_mask_storeu_epi32(datas + wp, (__mmask16)((1u << qc) - 1u), _mm512_maskz_compress_epi32(qm1, vd1));
                            wp += qc;
                        }
                        if (qm2 != 0u)
                        {
                            const __m512i vd2 = _mm512_loadu_si512((const void*)(datas + r_in + 32u));
                            const uint32_t qc = (uint32_t)__builtin_popcount((uint32_t)qm2);
                            _mm512_mask_storeu_epi32(datas + wp, (__mmask16)((1u << qc) - 1u), _mm512_maskz_compress_epi32(qm2, vd2));
                            wp += qc;
                        }
                        if (qm3 != 0u)
                        {
                            const __m512i vd3 = _mm512_loadu_si512((const void*)(datas + r_in + 48u));
                            const uint32_t qc = (uint32_t)__builtin_popcount((uint32_t)qm3);
                            _mm512_mask_storeu_epi32(datas + wp, (__mmask16)((1u << qc) - 1u), _mm512_maskz_compress_epi32(qm3, vd3));
                        }
                    }
                    split_w += nkeep;
                }
            }
            if (stop_b < 64u)
            {
                r_in += stop_b;
                const uint32_t smid = eng->macro_of_ident[datas[r_in]];
                if (smid != 0u)
                {
                    WfMacro* const sm = wf_pp_get_macro(eng, smid);
                    // In-place D1b: zero-param-use WF_MAC_FUNC (e.g. `assert(expr)` -> `((void)(0))` = 6 toks <= consumed!)
                    if (sm->mac_kind == WF_MAC_FUNC && r_in + 1u < count && kinds[r_in + 1u] == WF_TOK_LPAREN &&
                        (sm->flags & (BUSTER_WF_MAC_USES_PARAMS | BUSTER_WF_MAC_HAS_PASTE)) == 0u &&
                        sm->tok_count > 0u && sm->tok_count <= 32u)
                    {
                        if (__builtin_expect(!wf_pp_plan_valid(eng, smid, sm, mac_gen), 0)) wf_pp_classify_plain_body_cold(eng, sm, mac_gen);
                        if (sm->cached_mode == 1u)
                        {
                            bool closed = false;
                            const uint32_t after = wf_pp_skip_balanced_parens(kinds, r_in + 1u, count, &closed);
                            const uint32_t bn = sm->tok_count;
                            if (closed && split_w + bn <= after)
                            {
                                const uint32_t bs = sm->tok_start;
                                wf_soa_copy(kinds + split_w, datas + split_w,
                                            eng->pp_tok_kind + bs, eng->pp_tok_data + bs, bn);
                                wf_census_mac_stop(eng, WF_CMAC_FUNC_D1B, bn);
                                if ((sm->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) tile->saw_float = true;
                                split_w += bn;
                                r_in = after;
                                continue;
                            }
                        }
                    }
                    // In-place empty-wrapper & 1-param plain D2 WF_MAC_FUNC (e.g. yytestcase(x), ALWAYS(x), NEVER(x), UNUSED_PARAMETER(x)!):
                    if (sm->mac_kind == WF_MAC_FUNC && r_in + 1u < count && kinds[r_in + 1u] == WF_TOK_LPAREN &&
                        (sm->flags & (BUSTER_WF_MAC_VARIADIC | BUSTER_WF_MAC_HAS_PASTE)) == 0u &&
                        sm->param_count == 1u && sm->tok_count > 0u && sm->tok_count <= 32u)
                    {
                        if (__builtin_expect(!wf_pp_plan_valid(eng, smid, sm, mac_gen), 0)) wf_pp_classify_func_d2_cold(eng, sm, mac_gen, true);
                        if (sm->cached_mode == 1u || sm->cached_mode == 4u ||
                            ((sm->cached_mode == 7u || sm->cached_mode == 8u) && (sm->cached_has_flt & BUSTER_WF_CF_DYN) == 0u))
                        {
                            // Register-only burst lane for back-to-back 1-token-arg shrinking macros (e.g. ZYDIS_NOTMIN(a) ZYDIS_NOTMIN(b)):
                            if (sm->cached_mode == 1u && sm->tok_count <= 4u && sm->cached_pad == 1u &&
                                (sm->cached_has_flt & BUSTER_WF_CF_STR) == 0u &&
                                r_in + 3u < count && kinds[r_in + 3u] == WF_TOK_RPAREN)
                            {
                                const uint32_t bs = sm->tok_start;
                                const uint32_t bn = sm->tok_count;
                                const uint8_t* const bks = eng->pp_tok_kind + bs;
                                const uint32_t* const bds = eng->pp_tok_data + bs;
                                const uint32_t sm_id = sm->ident_id;
                                const uint32_t start_r = r_in;
                                if (__builtin_expect(bn == 2u && bks[0] != WF_TOK_PP_PARAM && bks[1] == WF_TOK_PP_PARAM, 1))
                                {
                                    // Specialized 2-token `(prefix, param)` gap-tolerant burst (e.g. `#define ZYDIS_NOTMIN(x) , x`):
                                    // Bridges up to 8 plain/single-macro gap tokens (`, 0, 0`, `, ZYAN_FALSE`, `}, { MNEM`)
                                    // so an entire table stays in-register without re-entering the 64B compactor!
                                    const uint8_t b0k = bks[0];
                                    const uint32_t b0d = bds[0];
                                    const uint16_t* const mac_of_id = eng->macro_of_ident;
                                    const bool b_flt = (sm->cached_has_flt & BUSTER_WF_CF_FLT) != 0u;
                                    uint32_t gap = 0u;
                                    while (r_in < count)
                                    {
                                        const uint8_t rk = kinds[r_in];
                                        if (rk == WF_TOK_MACRO_IDENT)
                                        {
                                            const uint32_t rd = datas[r_in];
                                            if (rd == sm_id)
                                            {
                                                if (r_in + 3u >= count || kinds[r_in + 1u] != WF_TOK_LPAREN ||
                                                    kinds[r_in + 3u] != WF_TOK_RPAREN || split_w + 2u > r_in + 4u) break;
                                                uint8_t ak0 = kinds[r_in + 2u];
                                                if (ak0 == WF_TOK_LPAREN || ak0 == WF_TOK_RPAREN || ak0 == WF_TOK_COMMA) break;
                                                uint32_t ad0 = datas[r_in + 2u];
                                                bool emit_arg = true;
                                                if (ak0 == WF_TOK_MACRO_IDENT)
                                                {
                                                    const uint32_t amid = mac_of_id[ad0];
                                                    const WfMacro* const am = amid != 0u ? wf_pp_get_macro(eng, amid) : NULL;
                                                    const WfMacro* const term = (am != NULL && am->mac_kind <= WF_MAC_SINGLE) ? wf_pp_resolve_single_fast(eng, am) : NULL;
                                                    if (term == NULL) break;
                                                    if (term->mac_kind == WF_MAC_EMPTY) emit_arg = false;
                                                    else
                                                    {
                                                        ak0 = term->single_kind;
                                                        ad0 = term->single_data;
                                                        if (__builtin_expect(ak0 == WF_TOK_FLOAT, 0)) tile->saw_float = true;
                                                    }
                                                }
                                                kinds[split_w] = b0k;
                                                datas[split_w] = b0d;
                                                split_w += 1u;
                                                if (__builtin_expect(emit_arg, 1))
                                                {
                                                    kinds[split_w] = ak0;
                                                    datas[split_w] = ad0;
                                                    split_w += 1u;
                                                }
                                                wf_census_mac_stop(eng, WF_CMAC_FUNC_1P_BURST, emit_arg ? 2u : 1u);
                                                if (__builtin_expect(b_flt, 0)) tile->saw_float = true;
                                                r_in += 4u;
                                                gap = 0u;
                                                continue;
                                            }
                                            if (gap >= 8u) break;
                                            const uint32_t gmid = mac_of_id[rd];
                                            if (gmid == 0u) break;
                                            const WfMacro* const gm = wf_pp_get_macro(eng, gmid);
                                            const WfMacro* const gterm = (gm->mac_kind <= WF_MAC_SINGLE) ? wf_pp_resolve_single_fast(eng, gm) : NULL;
                                            if (gterm == NULL) break;
                                            if (gterm->mac_kind == WF_MAC_EMPTY)
                                            {
                                                wf_census_mac_stop(eng, WF_CMAC_EMPTY, 0u);
                                            }
                                            else
                                            {
                                                wf_census_mac_stop(eng, WF_CMAC_SINGLE, 1u);
                                                kinds[split_w] = gterm->single_kind;
                                                datas[split_w] = gterm->single_data;
                                                if (__builtin_expect(gterm->single_kind == WF_TOK_FLOAT, 0)) tile->saw_float = true;
                                                split_w += 1u;
                                            }
                                            r_in += 1u;
                                            gap += 1u;
                                            continue;
                                        }
                                        if (gap >= 8u) break;
                                        kinds[split_w] = rk;
                                        datas[split_w] = datas[r_in];
                                        split_w += 1u;
                                        r_in += 1u;
                                        gap += 1u;
                                    }
                                    if (r_in != start_r) continue;
                                }
                                else
                                {
                                    while (r_in + 3u < count && kinds[r_in] == WF_TOK_MACRO_IDENT && datas[r_in] == sm_id &&
                                           kinds[r_in + 1u] == WF_TOK_LPAREN && kinds[r_in + 3u] == WF_TOK_RPAREN &&
                                           split_w + bn <= r_in + 4u)
                                    {
                                        uint8_t ak0 = kinds[r_in + 2u];
                                        if (ak0 == WF_TOK_LPAREN || ak0 == WF_TOK_RPAREN || ak0 == WF_TOK_COMMA) break;
                                        uint32_t ad0 = datas[r_in + 2u];
                                        bool emit_arg = true;
                                        if (ak0 == WF_TOK_MACRO_IDENT)
                                        {
                                            const uint32_t amid = eng->macro_of_ident[ad0];
                                            const WfMacro* const am = amid != 0u ? wf_pp_get_macro(eng, amid) : NULL;
                                            const WfMacro* const term = (am != NULL && am->mac_kind <= WF_MAC_SINGLE) ? wf_pp_resolve_single_fast(eng, am) : NULL;
                                            if (term == NULL) break;
                                            if (term->mac_kind == WF_MAC_EMPTY)
                                            {
                                                emit_arg = false;
                                            }
                                            else
                                            {
                                                ak0 = term->single_kind;
                                                ad0 = term->single_data;
                                                if (__builtin_expect(ak0 == WF_TOK_FLOAT, 0)) tile->saw_float = true;
                                            }
                                        }
                                        const uint32_t sw0 = split_w;
                                        for (uint32_t bi = 0u; bi < bn; bi += 1u)
                                        {
                                            if (bks[bi] == WF_TOK_PP_PARAM)
                                            {
                                                if (emit_arg)
                                                {
                                                    kinds[split_w] = ak0;
                                                    datas[split_w] = ad0;
                                                    split_w += 1u;
                                                }
                                            }
                                            else
                                            {
                                                kinds[split_w] = bks[bi];
                                                datas[split_w] = bds[bi];
                                                split_w += 1u;
                                            }
                                        }
                                        wf_census_mac_stop(eng, WF_CMAC_FUNC_1P_BURST, split_w - sw0);
                                        if (__builtin_expect((sm->cached_has_flt & BUSTER_WF_CF_FLT) != 0u, 0)) tile->saw_float = true;
                                        r_in += 4u;
                                    }
                                    if (r_in != start_r) continue;
                                }
                            }
                            uint32_t ai = r_in + 2u;
                            uint32_t dp = 1u;
                            bool closed = false;
                            bool clean_arg = true;
                            bool has_single_arg = false;
                            while (ai < count)
                            {
                                const uint8_t ak = kinds[ai];
                                if (ak == WF_TOK_LPAREN) dp += 1u;
                                else if (ak == WF_TOK_RPAREN)
                                {
                                    dp -= 1u;
                                    if (dp == 0u) { closed = true; break; }
                                }
                                else if (ak == WF_TOK_COMMA && dp == 1u)
                                {
                                    clean_arg = false;
                                    break;
                                }
                                else if (ak == WF_TOK_MACRO_IDENT)
                                {
                                    const uint32_t amid = eng->macro_of_ident[datas[ai]];
                                    const WfMacro* const am = amid != 0u ? wf_pp_get_macro(eng, amid) : NULL;
                                    const WfMacro* const term = (am != NULL && am->mac_kind <= WF_MAC_SINGLE) ? wf_pp_resolve_single_fast(eng, am) : NULL;
                                    if (term != NULL && (sm->cached_mode != 8u || term->mac_kind == WF_MAC_EMPTY || term->single_kind != WF_TOK_COMMA))
                                    {
                                        has_single_arg = true;
                                    }
                                    else
                                    {
                                        clean_arg = false;
                                        break;
                                    }
                                }
                                ai += 1u;
                            }
                            if (closed && clean_arg)
                            {
                                if (sm->cached_mode == 4u)
                                {
                                    wf_pp_replay_flat_deps(eng, smid);
                                    wf_census_mac_stop(eng, WF_CMAC_FUNC_WRAP_EMPTY, 0u);
                                    r_in = ai + 1u;
                                    continue;
                                }
                                const uint32_t as = r_in + 2u;
                                const uint32_t raw_al = ai - as;
                                if (raw_al <= 64u)
                                {
                                    uint8_t ak_buf[64];
                                    uint32_t ad_buf[64];
                                    uint32_t al = 0u;
                                    bool arg_flt = false;
                                    if (!has_single_arg)
                                    {
                                        al = raw_al;
                                        if (al > 0u) wf_soa_copy(ak_buf, ad_buf, kinds + as, datas + as, al);
                                    }
                                    else
                                    {
                                        for (uint32_t k_i = as; k_i < ai; k_i += 1u)
                                        {
                                            if (kinds[k_i] == WF_TOK_MACRO_IDENT)
                                            {
                                                const WfMacro* const term = wf_pp_resolve_single_fast(eng, &eng->macros[eng->macro_of_ident[datas[k_i]]]);
                                                if (term->mac_kind == WF_MAC_SINGLE)
                                                {
                                                    ak_buf[al] = term->single_kind;
                                                    ad_buf[al] = term->single_data;
                                                    if (term->single_kind == WF_TOK_FLOAT) arg_flt = true;
                                                    al += 1u;
                                                }
                                            }
                                            else
                                            {
                                                ak_buf[al] = kinds[k_i];
                                                ad_buf[al] = datas[k_i];
                                                al += 1u;
                                            }
                                        }
                                    }
                                    const uint32_t out_need = (uint32_t)sm->cached_need + (uint32_t)sm->cached_pad * al;
                                    if (split_w + out_need <= ai + 1u)
                                    {
                                        const uint32_t bs = (sm->cached_mode >= 7u) ? sm->param_start : sm->tok_start;
                                        const uint32_t bn = (sm->cached_mode >= 7u) ? ((uint32_t)sm->cached_need + (uint32_t)sm->cached_pad) : sm->tok_count;
                                        const uint8_t* const bks = eng->pp_tok_kind + bs;
                                        const uint8_t* const bfls = eng->pp_tok_flags + bs;
                                        const uint32_t* const bds = eng->pp_tok_data + bs;
                                        bool str_ok = true;
                                        for (uint32_t bi = 0u; bi < bn; bi += 1u)
                                        {
                                            if (bks[bi] == WF_TOK_PP_PARAM && (bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
                                            {
                                                str_ok = false;
                                                break;
                                            }
                                        }
                                        if (str_ok)
                                        {
                                            if (sm->cached_mode >= 7u) wf_pp_replay_flat_deps(eng, smid);
                                            const uint32_t sw0 = split_w;
                                            for (uint32_t bi = 0u; bi < bn; bi += 1u)
                                            {
                                                if (bks[bi] == WF_TOK_PP_PARAM)
                                                {
                                                    if (al > 0u)
                                                    {
                                                        wf_soa_copy(kinds + split_w, datas + split_w, ak_buf, ad_buf, al);
                                                        split_w += al;
                                                    }
                                                }
                                                else
                                                {
                                                    kinds[split_w] = bks[bi];
                                                    datas[split_w] = bds[bi];
                                                    split_w += 1u;
                                                }
                                            }
                                            const uint32_t pkind = sm->cached_mode == 7u ? WF_CMAC_FUNC_D2_FLAT7
                                                                 : (sm->cached_mode == 8u ? WF_CMAC_FUNC_D2_FLAT8 : WF_CMAC_FUNC_D2_PLAIN);
                                            wf_census_mac_stop(eng, pkind, split_w - sw0);
                                            if ((sm->cached_has_flt & BUSTER_WF_CF_FLT) != 0u || arg_flt) tile->saw_float = true;
                                            r_in = ai + 1u;
                                            continue;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    // In-place pre-flattened cached_mode==5u macro when slack suffices:
                    if ((sm->mac_kind == WF_MAC_OBJECT || sm->mac_kind == WF_MAC_SINGLE) &&
                        sm->cached_mode == 5u && split_w + (uint32_t)sm->cached_need <= r_in + 1u &&
                        wf_pp_plan_valid(eng, smid, sm, mac_gen))
                    {
                        wf_pp_replay_flat_deps(eng, smid);
                        const uint32_t fn = (uint32_t)sm->cached_need;
                        if (fn > 0u)
                        {
                            const uint32_t fs = sm->param_start;
                            wf_soa_copy(kinds + split_w, datas + split_w,
                                        eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                            split_w += fn;
                        }
                        wf_census_mac_stop(eng, WF_CMAC_OBJ_FLAT, fn);
                        if ((sm->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) tile->saw_float = true;
                        r_in += 1u;
                        continue;
                    }
                    // In-place plain WF_MAC_OBJECT when slack suffices (e.g. NULL, __THROW after slack built up!):
                    if (sm->mac_kind == WF_MAC_OBJECT && (sm->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u &&
                        sm->tok_count > 0u && sm->tok_count <= 32u && split_w + sm->tok_count <= r_in + 1u)
                    {
                        if (__builtin_expect(!wf_pp_plan_valid(eng, smid, sm, mac_gen), 0)) wf_pp_classify_plain_body_cold(eng, sm, mac_gen);
                        if (sm->cached_mode == 1u)
                        {
                            const uint32_t bs = sm->tok_start;
                            const uint32_t bn = sm->tok_count;
                            wf_soa_copy(kinds + split_w, datas + split_w,
                                        eng->pp_tok_kind + bs, eng->pp_tok_data + bs, bn);
                            wf_census_mac_stop(eng, WF_CMAC_OBJ_PLAIN, bn);
                            if ((sm->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) tile->saw_float = true;
                            split_w += bn;
                            r_in += 1u;
                            continue;
                        }
                    }
                }
                break;
            }
            r_in = skip_to != 0u ? skip_to : (r_in + 64u);
            continue;
        }

        // Tail < 64 tokens:
        if (kinds[r_in] != WF_TOK_MACRO_IDENT)
        {
            if (split_w < r_in)
            {
                kinds[split_w] = kinds[r_in];
                datas[split_w] = datas[r_in];
            }
            split_w += 1u;
            r_in += 1u;
            continue;
        }
        const uint32_t mid = eng->macro_of_ident[datas[r_in]];
        if (mid == 0u)
        {
            kinds[split_w] = WF_TOK_IDENT;
            datas[split_w] = datas[r_in];
            split_w += 1u;
            r_in += 1u;
            continue;
        }
        WfMacro* const mac = wf_pp_get_macro(eng, mid);
        if (mac->mac_kind <= WF_MAC_SINGLE)
        {
            const WfMacro* const term = wf_pp_resolve_single_fast(eng, mac);
            if (term != NULL)
            {
                if (term->mac_kind == WF_MAC_SINGLE)
                {
                    wf_census_mac_stop(eng, WF_CMAC_SINGLE, 1u);
                    kinds[split_w] = term->single_kind;
                    datas[split_w] = term->single_data;
                    if (term->single_kind == WF_TOK_FLOAT) tile->saw_float = true;
                    split_w += 1u;
                }
                else
                {
                    wf_census_mac_stop(eng, WF_CMAC_EMPTY, 0u);
                }
                r_in += 1u;
                continue;
            }
        }
        if ((mac->mac_kind == WF_MAC_OBJECT || mac->mac_kind == WF_MAC_SINGLE) &&
            mac->cached_mode == 5u && split_w + (uint32_t)mac->cached_need <= r_in + 1u &&
            wf_pp_plan_valid(eng, mid, mac, mac_gen))
        {
            wf_pp_replay_flat_deps(eng, mid);
            const uint32_t fn = (uint32_t)mac->cached_need;
            if (fn > 0u)
            {
                const uint32_t fs = mac->param_start;
                wf_soa_copy(kinds + split_w, datas + split_w,
                            eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                split_w += fn;
            }
            wf_census_mac_stop(eng, WF_CMAC_OBJ_FLAT, fn);
            if ((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) tile->saw_float = true;
            r_in += 1u;
            continue;
        }
        if (mac->mac_kind == WF_MAC_FUNC && r_in + 1u < count)
        {
            const uint8_t nk = kinds[r_in + 1u];
            if (nk != WF_TOK_LPAREN && nk != WF_TOK_MACRO_IDENT)
            {
                kinds[split_w] = wf_pp_base_kind_for_id(mac->ident_id);
                datas[split_w] = datas[r_in];
                split_w += 1u;
                r_in += 1u;
                continue;
            }
            if (mac->tok_count == 0u && nk == WF_TOK_LPAREN)
            {
                bool closed = false;
                const uint32_t after = wf_pp_skip_balanced_parens(kinds, r_in + 1u, count, &closed);
                if (closed)
                {
                    wf_census_mac_stop(eng, WF_CMAC_FUNC_EMPTY, 0u);
                    r_in = after;
                    continue;
                }
            }
        }
        break;
    }
    if (r_in >= count)
    {
        tile->count = split_w;
        memset(kinds + split_w, 0, BUSTER_WF_TILE_PAD);
        eng->pp_deferred_macro = false;
        eng->pp_deferred_pos = split_w;
        result = split_w;
    }
    else
    {
        result = wf_pp_expand_tile_phase2_cold(eng, start_count, split_w, r_in, is_eof);
    }
    return result;
}

static inline uint32_t wf_pp_find_paste_special_avx(const uint8_t* bks, uint32_t bi, uint32_t tbn)
{
    uint32_t result;
    bool done = false;
    const __m512i vpar = _mm512_set1_epi8((char)WF_TOK_PP_PARAM);
    const __m512i vpst = _mm512_set1_epi8((char)WF_TOK_PP_PASTE);
    const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
    uint32_t i = bi;
    while (i < tbn)
    {
        const uint32_t rem = tbn - i;
        const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
        const __m512i vk = _mm512_maskz_loadu_epi8(rm, bks + i);
        const uint64_t m = (uint64_t)(_mm512_mask_cmpeq_epi8_mask(rm, vk, vpar) |
                                      _mm512_mask_cmpeq_epi8_mask(rm, vk, vpst) |
                                      _mm512_mask_cmpeq_epi8_mask(rm, vk, vmac));
        if (m != 0u)
        {
            result = i + (uint32_t)__builtin_ctzll(m);
            done = true;
            break;
        }
        i += (rem < 64u ? rem : 64u);
    }
    if (!done)
    {
        result = tbn;
    }
    return result;
}

static inline int32_t wf_pp_finalize_pasted_tok(
    WfEngine* eng, uint32_t self_ident_id, uint8_t* io_k, uint8_t* io_l, uint32_t* io_d)
{
    int32_t result;
    bool done = false;
    uint8_t ck = *io_k;
    if (ck == WF_TOK_PP_PLACEMARKER)
    {
        result = 0;
    }
    else
    {
        if (ck == WF_TOK_MACRO_IDENT)
        {
            const uint32_t cd = *io_d;
            if (cd == self_ident_id)
            {
                result = -1;
                done = true;
            }
            else
            {
                const uint32_t pmid = eng->macro_of_ident[cd];
                if (pmid == 0u)
                {
                    *io_k = wf_pp_base_kind_for_id(cd);
                    result = 1;
                    done = true;
                }
                else
                {
                    const WfMacro* const pm = wf_pp_get_macro(eng, pmid);
                    const WfMacro* const term = (pm->mac_kind <= WF_MAC_SINGLE) ? wf_pp_resolve_single_fast(eng, pm) : NULL;
                    if (term == NULL)
                    {
                        result = -1;
                        done = true;
                    }
                    else
                    {
                        if (term->mac_kind == WF_MAC_EMPTY)
                        {
                            result = 0;
                            done = true;
                        }
                        else
                        {
                            *io_k = term->single_kind;
                            *io_l = term->single_len;
                            *io_d = term->single_data;
                            ck = term->single_kind;
                        }
                    }
                }
            }
        }
        if (!done)
        {
            if (ck == WF_TOK_OTHER || ck == WF_TOK_PP_EMPTY || ck == WF_TOK_PP_NUMBER)
            {
                result = -1;
            }
            else
            {
                result = 1;
            }
        }
    }
    return result;
}

static inline bool wf_pp_expand_arg_local(
    WfEngine* eng, const WfTile* tile, uint32_t as, uint32_t ae, uint32_t inv_soff,
    uint8_t* lk, uint32_t* ld, uint32_t* out_n)
{
    bool result;
    bool done = false;
    uint32_t n = 0u;
    for (uint32_t k_i = as; k_i < ae; k_i += 1u)
    {
        const uint8_t tk = tile->kind[k_i];
        if (tk == WF_TOK_PP_NUMBER)
        {
            result = false;
            done = true;
            break;
        }
        if (tk == WF_TOK_MACRO_IDENT)
        {
            WfMacro* const am = &eng->macros[eng->macro_of_ident[tile->data[k_i]]];
            if (n + 32u > 64u)
            {
                result = false;
                done = true;
                break;
            }
            n = wf_pp_emit_plain_obj(eng, am, inv_soff, lk, ld, n);
        }
        else
        {
            if (n >= 64u)
            {
                result = false;
                done = true;
                break;
            }
            lk[n] = tk;
            ld[n] = tile->data[k_i];
            n += 1u;
        }
    }
    if (!done)
    {
        *out_n = n;
        result = true;
    }
    return result;
}

// Fast flat-template executor for cm==9 (compiled macros with runtime ## token pasting, e.g. __MATHCALL*, UINT64_C, Glue)!
// Single-pass direct-to-output (AVX-512 plain-run scan, zero intermediate scratch buffers!).
BUSTER_WF_WARM_FE
static bool wf_pp_exec_paste_template_cold(
    WfEngine* eng, WfTile* tile, const WfMacro* mac, uint32_t mid,
    const uint32_t* arg_s, const uint32_t* arg_e, bool has_simple_arg_mac, bool arg_has_flt,
    uint32_t inv_soff, uint32_t after_rparen,
    uint8_t* out_k, uint32_t* out_d, uint32_t* io_out_n, uint32_t out_cap)
{
    bool result;
    bool done = false;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t tbs = mac->param_start;
    const uint32_t tbn = (uint32_t)mac->cached_need + (uint32_t)mac->cached_pad;
    const uint8_t* const bks = eng->pp_tok_kind + tbs;
    const uint8_t* const bfls = eng->pp_tok_flags + tbs;
    const uint32_t* const bds = eng->pp_tok_data + tbs;

    // Ultra-fast 1-paste shortcut (e.g. UINT64_C(c) = c ## ULL, CAT(a, b) = a ## b): zero stack buffers!
    if (__builtin_expect(tbn == 3u && bks[1] == WF_TOK_PP_PASTE && !has_simple_arg_mac, 0))
    {
        const uint32_t out_n0 = *io_out_n;
        if (out_n0 < out_cap)
        {
            uint8_t lk = 0u, rk = 0u;
            uint32_t ld = 0u, rd = 0u;
            bool ok_lr = true;
            if (bks[0] == WF_TOK_PP_PARAM)
            {
                if ((bfls[0] & BUSTER_WF_PP_PARAM_STR) != 0u) ok_lr = false;
                else
                {
                    const uint32_t pi = bds[0];
                    const uint32_t as = arg_s[pi];
                    if (arg_e[pi] - as != 1u || kinds[as] == WF_TOK_PP_NUMBER) ok_lr = false;
                    else
                    {
                        lk = kinds[as] == WF_TOK_MACRO_IDENT ? wf_pp_base_kind_for_id(datas[as]) : kinds[as];
                        ld = datas[as];
                    }
                }
            }
            else if (bks[0] != WF_TOK_MACRO_IDENT)
            {
                lk = bks[0];
                ld = bds[0];
            }
            else ok_lr = false;

            if (ok_lr)
            {
                if (bks[2] == WF_TOK_PP_PARAM)
                {
                    if ((bfls[2] & BUSTER_WF_PP_PARAM_STR) != 0u) ok_lr = false;
                    else
                    {
                        const uint32_t pi = bds[2];
                        const uint32_t as = arg_s[pi];
                        if (arg_e[pi] - as != 1u || kinds[as] == WF_TOK_PP_NUMBER) ok_lr = false;
                        else
                        {
                            rk = kinds[as] == WF_TOK_MACRO_IDENT ? wf_pp_base_kind_for_id(datas[as]) : kinds[as];
                            rd = datas[as];
                        }
                    }
                }
                else if (bks[2] != WF_TOK_MACRO_IDENT)
                {
                    rk = bks[2];
                    rd = bds[2];
                }
                else ok_lr = false;
            }

            if (ok_lr)
            {
                uint8_t ck = 0u, cl = 0u;
                uint32_t cd = 0u;
                if (wf_pp_paste_pair_fast(eng, lk, 0u, ld, rk, 0u, rd, &ck, &cl, &cd) &&
                    ck != WF_TOK_MACRO_IDENT && ck != WF_TOK_OTHER && ck != WF_TOK_PP_EMPTY && ck != WF_TOK_PP_NUMBER)
                {
                    if (after_rparen < tile->count && kinds[after_rparen] == WF_TOK_LPAREN &&
                        (ck == WF_TOK_IDENT || (ck >= WF_TOK_KW_FIRST && ck <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, cd))
                    {
                        result = false;
                        done = true;
                    }
                    else
                    {
                        wf_pp_replay_flat_deps(eng, mid);
                        out_k[out_n0] = ck;
                        out_d[out_n0] = cd;
                        *io_out_n = out_n0 + 1u;
                        if (ck == WF_TOK_FLOAT || arg_has_flt) tile->saw_float = true;
                        result = true;
                        done = true;
                    }
                }
            }
        }
    }
    if (!done)
    {
        bool has_flt = ((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) || arg_has_flt;
        const uint32_t out_n0 = *io_out_n;
        uint32_t out_n = out_n0;
        uint32_t bi = 0u;
        while (!done && bi < tbn)
        {
            const uint8_t bk = bks[bi];
            const bool next_paste = (bi + 1u < tbn && bks[bi + 1u] == WF_TOK_PP_PASTE);
            if (__builtin_expect(!next_paste, 1))
            {
                if (bk == WF_TOK_PP_PARAM)
                {
                    const uint32_t pi = bds[bi];
                    const uint32_t as = arg_s[pi];
                    const uint32_t ae = arg_e[pi];
                    if ((bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
                    {
                        if (out_n >= out_cap)
                        {
                            result = false;
                            done = true;
                            break;
                        }
                        const uint32_t soff = wf_pp_stringify_soa_cold(eng, tile, as, ae);
                        out_k[out_n] = WF_TOK_STR;
                        out_d[out_n] = soff;
                        out_n += 1u;
                    }
                    else if (ae > as)
                    {
                        const uint32_t al = ae - as;
                        const bool is_raw = (bfls[bi] & BUSTER_WF_PP_PARAM_RAW) != 0u;
                        if (!has_simple_arg_mac && !is_raw)
                        {
                            if (out_n + al > out_cap)
                            {
                                result = false;
                                done = true;
                                break;
                            }
                            for (uint32_t k_i = as; k_i < ae; k_i += 1u)
                            {
                                if (kinds[k_i] == WF_TOK_PP_NUMBER)
                                {
                                    result = false;
                                    done = true;
                                    break;
                                }
                            }
                            if (!done)
                            {
                                wf_soa_copy(out_k + out_n, out_d + out_n, kinds + as, datas + as, al);
                                out_n += al;
                            }
                        }
                        else if (is_raw)
                        {
                            if (out_n + al > out_cap)
                            {
                                result = false;
                                done = true;
                                break;
                            }
                            for (uint32_t k_i = as; k_i < ae; k_i += 1u)
                            {
                                uint8_t tk = kinds[k_i];
                                if (tk == WF_TOK_PP_NUMBER)
                                {
                                    result = false;
                                    done = true;
                                    break;
                                }
                                if (tk == WF_TOK_MACRO_IDENT) tk = wf_pp_base_kind_for_id(datas[k_i]);
                                out_k[out_n] = tk;
                                out_d[out_n] = datas[k_i];
                                out_n += 1u;
                            }
                        }
                        else
                        {
                            for (uint32_t k_i = as; k_i < ae; k_i += 1u)
                            {
                                if (kinds[k_i] == WF_TOK_MACRO_IDENT)
                                {
                                    WfMacro* const am = &eng->macros[eng->macro_of_ident[datas[k_i]]];
                                    if (out_n + 32u > out_cap)
                                    {
                                        result = false;
                                        done = true;
                                        break;
                                    }
                                    out_n = wf_pp_emit_plain_obj(eng, am, inv_soff, out_k, out_d, out_n);
                                }
                                else
                                {
                                    if (kinds[k_i] == WF_TOK_PP_NUMBER || out_n >= out_cap)
                                    {
                                        result = false;
                                        done = true;
                                        break;
                                    }
                                    out_k[out_n] = kinds[k_i];
                                    out_d[out_n] = datas[k_i];
                                    out_n += 1u;
                                }
                            }
                        }
                    }
                    bi += 1u;
                    continue;
                }
                if (bk == WF_TOK_MACRO_IDENT)
                {
                    WfMacro* const dm = &eng->macros[eng->macro_of_ident[bds[bi]]];
                    if (dm->mac_kind == WF_MAC_DYNAMIC && dm->dyn_kind == 3u)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    if (out_n + 4u > out_cap)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    out_n = wf_pp_emit_plain_obj(eng, dm, inv_soff, out_k, out_d, out_n);
                    bi += 1u;
                    continue;
                }
                if (bk == WF_TOK_PP_PASTE)
                {
                    bi += 1u;
                    continue;
                }
                uint32_t sp = wf_pp_find_paste_special_avx(bks, bi + 1u, tbn);
                if (sp < tbn && bks[sp] == WF_TOK_PP_PASTE) sp -= 1u;
                const uint32_t rl = sp - bi;
                if (out_n + rl > out_cap)
                {
                    result = false;
                    done = true;
                    break;
                }
                wf_soa_copy(out_k + out_n, out_d + out_n, bks + bi, bds + bi, rl);
                out_n += rl;
                bi = sp;
                continue;
            }

            // Paste chain starting at `bi`: resolve left operand (emitting prefix tokens if multi-token param).
            uint8_t ck = WF_TOK_PP_PLACEMARKER;
            uint8_t cl = 0u;
            uint32_t cd = 0u;
            if (bk == WF_TOK_PP_PARAM)
            {
                const uint32_t pi = bds[bi];
                const uint32_t as = arg_s[pi];
                const uint32_t ae = arg_e[pi];
                if ((bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
                {
                    ck = WF_TOK_STR;
                    cd = wf_pp_stringify_soa_cold(eng, tile, as, ae);
                }
                else if (ae > as)
                {
                    const bool is_raw = (bfls[bi] & BUSTER_WF_PP_PARAM_RAW) != 0u;
                    if (has_simple_arg_mac && !is_raw)
                    {
                        uint8_t ex_k[64];
                        uint32_t ex_d[64], ex_n = 0u;
                        if (!wf_pp_expand_arg_local(eng, tile, as, ae, inv_soff, ex_k, ex_d, &ex_n))
                        {
                            result = false;
                            done = true;
                            break;
                        }
                        if (ex_n > 0u)
                        {
                            if (ex_n > 1u)
                            {
                                const uint32_t pre = ex_n - 1u;
                                if (out_n + pre > out_cap)
                                {
                                    result = false;
                                    done = true;
                                    break;
                                }
                                wf_soa_copy(out_k + out_n, out_d + out_n, ex_k, ex_d, pre);
                                out_n += pre;
                            }
                            ck = ex_k[ex_n - 1u];
                            cd = ex_d[ex_n - 1u];
                        }
                    }
                    else
                    {
                        const uint32_t al = ae - as;
                        if (al > 1u)
                        {
                            const uint32_t pre = al - 1u;
                            if (out_n + pre > out_cap)
                            {
                                result = false;
                                done = true;
                                break;
                            }
                            for (uint32_t k_i = as; k_i < ae - 1u; k_i += 1u)
                            {
                                uint8_t tk = kinds[k_i];
                                if (tk == WF_TOK_PP_NUMBER)
                                {
                                    result = false;
                                    done = true;
                                    break;
                                }
                                if (tk == WF_TOK_MACRO_IDENT) tk = wf_pp_base_kind_for_id(datas[k_i]);
                                out_k[out_n] = tk;
                                out_d[out_n] = datas[k_i];
                                out_n += 1u;
                            }
                        }
                        const uint32_t li = ae - 1u;
                        if (kinds[li] == WF_TOK_PP_NUMBER)
                        {
                            result = false;
                            done = true;
                            break;
                        }
                        ck = kinds[li] == WF_TOK_MACRO_IDENT ? wf_pp_base_kind_for_id(datas[li]) : kinds[li];
                        cd = datas[li];
                    }
                }
            }
            else if (bk == WF_TOK_MACRO_IDENT)
            {
                const WfMacro* const dm = &eng->macros[eng->macro_of_ident[bds[bi]]];
                if (dm->mac_kind != WF_MAC_DYNAMIC || !(dm->dyn_kind == 1u || dm->dyn_kind == 2u || dm->dyn_kind == 6u))
                {
                    result = false;
                    done = true;
                    break;
                }
                WfPpTok dinv = { .src_off = inv_soff };
                const WfPpTok dt = wf_pp_eval_dynamic_cold(eng, dm, &dinv);
                ck = dt.kind;
                cd = dt.data;
            }
            else
            {
                ck = bk;
                cd = bds[bi];
            }
            bi += 1u;

            while (!done && bi + 1u < tbn && bks[bi] == WF_TOK_PP_PASTE)
            {
                const uint8_t rbk = bks[bi + 1u];
                uint8_t rk = WF_TOK_PP_PLACEMARKER;
                uint32_t rd = 0u;
                uint32_t multi_s = 0u;
                uint32_t multi_e = 0u;
                uint8_t rex_k[64];
                uint32_t rex_d[64], rex_n = 0u;
                if (rbk == WF_TOK_PP_PARAM)
                {
                    const uint32_t pi = bds[bi + 1u];
                    const uint32_t as = arg_s[pi];
                    const uint32_t ae = arg_e[pi];
                    if ((bfls[bi + 1u] & BUSTER_WF_PP_PARAM_STR) != 0u)
                    {
                        rk = WF_TOK_STR;
                        rd = wf_pp_stringify_soa_cold(eng, tile, as, ae);
                    }
                    else if (ae > as)
                    {
                        const bool is_raw = (bfls[bi + 1u] & BUSTER_WF_PP_PARAM_RAW) != 0u;
                        if (has_simple_arg_mac && !is_raw)
                        {
                            if (!wf_pp_expand_arg_local(eng, tile, as, ae, inv_soff, rex_k, rex_d, &rex_n))
                            {
                                result = false;
                                done = true;
                                break;
                            }
                            if (rex_n > 0u)
                            {
                                rk = rex_k[0];
                                rd = rex_d[0];
                            }
                        }
                        else
                        {
                            if (kinds[as] == WF_TOK_PP_NUMBER)
                            {
                                result = false;
                                done = true;
                                break;
                            }
                            rk = kinds[as] == WF_TOK_MACRO_IDENT ? wf_pp_base_kind_for_id(datas[as]) : kinds[as];
                            rd = datas[as];
                            if (ae - as > 1u)
                            {
                                multi_s = as + 1u;
                                multi_e = ae;
                            }
                        }
                    }
                }
                else if (rbk == WF_TOK_MACRO_IDENT)
                {
                    const WfMacro* const dm = &eng->macros[eng->macro_of_ident[bds[bi + 1u]]];
                    if (dm->mac_kind != WF_MAC_DYNAMIC || !(dm->dyn_kind == 1u || dm->dyn_kind == 2u || dm->dyn_kind == 6u))
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    WfPpTok dinv = { .src_off = inv_soff };
                    const WfPpTok dt = wf_pp_eval_dynamic_cold(eng, dm, &dinv);
                    rk = dt.kind;
                    rd = dt.data;
                }
                else
                {
                    rk = rbk;
                    rd = bds[bi + 1u];
                }
                bi += 2u;

                if (ck == WF_TOK_PP_PLACEMARKER)
                {
                    ck = rk;
                    cd = rd;
                }
                else if (rk != WF_TOK_PP_PLACEMARKER)
                {
                    if (!wf_pp_paste_pair_fast(eng, ck, 0u, cd, rk, 0u, rd, &ck, &cl, &cd))
                    {
                        WfPpTok t_l = { .kind = ck, .len = 0u, .data = cd, .src_off = inv_soff };
                        WfPpTok t_r = { .kind = rk, .len = 0u, .data = rd, .src_off = inv_soff };
                        const WfPpTok res = wf_pp_paste_pair_cold(eng, &t_l, &t_r);
                        ck = res.kind;
                        cd = res.data;
                    }
                }
                if (__builtin_expect(rex_n > 1u, 0))
                {
                    const int32_t fin = wf_pp_finalize_pasted_tok(eng, mac->ident_id, &ck, &cl, &cd);
                    if (fin < 0)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    if (fin > 0)
                    {
                        if (out_n >= out_cap)
                        {
                            result = false;
                            done = true;
                            break;
                        }
                        if (ck == WF_TOK_FLOAT) has_flt = true;
                        out_k[out_n] = ck;
                        out_d[out_n] = cd;
                        out_n += 1u;
                    }
                    const bool more_paste = (bi + 1u < tbn && bks[bi] == WF_TOK_PP_PASTE);
                    const uint32_t emit_n = more_paste ? (rex_n - 2u) : (rex_n - 1u);
                    if (emit_n > 0u)
                    {
                        if (out_n + emit_n > out_cap)
                        {
                            result = false;
                            done = true;
                            break;
                        }
                        wf_soa_copy(out_k + out_n, out_d + out_n, rex_k + 1u, rex_d + 1u, emit_n);
                        out_n += emit_n;
                    }
                    if (more_paste)
                    {
                        ck = rex_k[rex_n - 1u];
                        cd = rex_d[rex_n - 1u];
                    }
                    else
                    {
                        ck = WF_TOK_PP_PLACEMARKER;
                        break;
                    }
                }
                else if (__builtin_expect(multi_e > multi_s, 0))
                {
                    const int32_t fin = wf_pp_finalize_pasted_tok(eng, mac->ident_id, &ck, &cl, &cd);
                    if (fin < 0)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    if (fin > 0)
                    {
                        if (out_n >= out_cap)
                        {
                            result = false;
                            done = true;
                            break;
                        }
                        if (ck == WF_TOK_FLOAT) has_flt = true;
                        out_k[out_n] = ck;
                        out_d[out_n] = cd;
                        out_n += 1u;
                    }
                    const bool more_paste = (bi + 1u < tbn && bks[bi] == WF_TOK_PP_PASTE);
                    const uint32_t emit_end = more_paste ? (multi_e - 1u) : multi_e;
                    if (out_n + (emit_end - multi_s) > out_cap)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    for (uint32_t k_i = multi_s; k_i < emit_end; k_i += 1u)
                    {
                        uint8_t tk = kinds[k_i];
                        if (tk == WF_TOK_PP_NUMBER)
                        {
                            result = false;
                            done = true;
                            break;
                        }
                        if (tk == WF_TOK_MACRO_IDENT) tk = wf_pp_base_kind_for_id(datas[k_i]);
                        out_k[out_n] = tk;
                        out_d[out_n] = datas[k_i];
                        out_n += 1u;
                    }
                    if (!done)
                    {
                        if (more_paste)
                        {
                            const uint32_t li = multi_e - 1u;
                            if (kinds[li] == WF_TOK_PP_NUMBER)
                            {
                                result = false;
                                done = true;
                                break;
                            }
                            ck = kinds[li] == WF_TOK_MACRO_IDENT ? wf_pp_base_kind_for_id(datas[li]) : kinds[li];
                            cd = datas[li];
                        }
                        else
                        {
                            ck = WF_TOK_PP_PLACEMARKER;
                            break;
                        }
                    }
                }
            }
            if (!done)
            {
                const int32_t fin = wf_pp_finalize_pasted_tok(eng, mac->ident_id, &ck, &cl, &cd);
                if (fin < 0)
                {
                    result = false;
                    done = true;
                    break;
                }
                if (fin > 0)
                {
                    if (out_n >= out_cap)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    if (ck == WF_TOK_FLOAT) has_flt = true;
                    out_k[out_n] = ck;
                    out_d[out_n] = cd;
                    out_n += 1u;
                }
            }
        }
        if (!done)
        {
            // Safety: if final token is an active WF_MAC_FUNC followed by `(`, delegate to Case E.
            if (out_n > out_n0 && after_rparen < tile->count && kinds[after_rparen] == WF_TOK_LPAREN)
            {
                const uint8_t lk = out_k[out_n - 1u];
                if ((lk == WF_TOK_IDENT || (lk >= WF_TOK_KW_FIRST && lk <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, out_d[out_n - 1u]))
                {
                    result = false;
                    done = true;
                }
            }
            if (!done)
            {
                wf_pp_replay_flat_deps(eng, mid);
                *io_out_n = out_n;
                if (has_flt) tile->saw_float = true;
                result = true;
            }
        }
    }
    return result;
}

// Single-pass AVX-512 direct-to-output cm==9 paste template executor inside wf_pp_expand_stream_cold (accelerates X-macros like M_DEF_OP & M_CAT!).
BUSTER_WF_WARM_FE
static bool wf_pp_exec_paste_template_stream_cold(
    WfEngine* eng, const WfMacro* mac, uint32_t mid,
    const WfPpTok* scratch, const uint32_t* arg_start, const uint32_t* arg_len,
    uint8_t inv_flags, uint32_t inv_soff, bool next_is_lparen,
    WfPpTok* out_toks, uint32_t* io_oc, uint32_t out_cap)
{
    bool result;
    bool done = false;
    const uint32_t tbs = mac->param_start;
    const uint32_t tbn = (uint32_t)mac->cached_need + (uint32_t)mac->cached_pad;
    const uint8_t* const bks = eng->pp_tok_kind + tbs;
    const uint8_t* const bls = eng->pp_tok_len + tbs;
    const uint8_t* const bfls = eng->pp_tok_flags + tbs;
    const uint32_t* const bds = eng->pp_tok_data + tbs;

    const uint32_t oc0 = *io_oc;
    uint32_t oc = oc0;
    uint32_t bi = 0u;
    while (!done && bi < tbn)
    {
        const uint8_t bk = bks[bi];
        const bool next_paste = (bi + 1u < tbn && bks[bi + 1u] == WF_TOK_PP_PASTE);
        if (__builtin_expect(!next_paste, 1))
        {
            if (bk == WF_TOK_PP_PARAM)
            {
                const uint32_t pi = bds[bi];
                const uint32_t as = arg_start[pi];
                const uint32_t al = arg_len[pi];
                if ((bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
                {
                    if (oc >= out_cap)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    out_toks[oc++] = wf_pp_stringify_cold(eng, scratch + as, al, inv_soff, bfls[bi] & BUSTER_WF_PP_SPACE);
                }
                else if (al > 0u)
                {
                    if (oc + al > out_cap)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    memcpy(out_toks + oc, scratch + as, (size_t)al * sizeof(WfPpTok));
                    out_toks[oc].flags = (uint8_t)((out_toks[oc].flags & ~BUSTER_WF_PP_SPACE) | (bfls[bi] & BUSTER_WF_PP_SPACE));
                    oc += al;
                }
                bi += 1u;
                continue;
            }
            if (__builtin_expect(bk == WF_TOK_MACRO_IDENT, 0))
            {
                const uint32_t dmid = bds[bi] < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[bds[bi]] : 0u;
                const WfMacro* const dm = dmid != 0u ? wf_pp_get_macro(eng, dmid) : NULL;
                if (dm == NULL || dm->mac_kind != WF_MAC_DYNAMIC ||
                    !(dm->dyn_kind == 1u || dm->dyn_kind == 2u || dm->dyn_kind == 6u) || oc >= out_cap)
                {
                    result = false;
                    done = true;
                    break;
                }
                WfPpTok dinv = { .flags = (uint8_t)(bfls[bi] & BUSTER_WF_PP_SPACE), .src_off = inv_soff };
                out_toks[oc++] = wf_pp_eval_dynamic_cold(eng, dm, &dinv);
                bi += 1u;
                continue;
            }
            if (__builtin_expect(bk == WF_TOK_PP_PASTE, 0))
            {
                bi += 1u;
                continue;
            }
            uint32_t sp = wf_pp_find_paste_special_avx(bks, bi + 1u, tbn);
            if (sp < tbn && bks[sp] == WF_TOK_PP_PASTE) sp -= 1u;
            const uint32_t rl = sp - bi;
            if (oc + rl > out_cap)
            {
                result = false;
                done = true;
                break;
            }
            WfPpTok* const dst = out_toks + oc;
            for (uint32_t j = 0u; j < rl; j += 1u)
            {
                dst[j] = (WfPpTok){
                    .kind = bks[bi + j],
                    .len = bls[bi + j],
                    .flags = (uint8_t)(bfls[bi + j] & BUSTER_WF_PP_SPACE),
                    .hs_len = 0u,
                    .data = bds[bi + j],
                    .src_off = inv_soff,
                    .hs_off = 0u,
                };
            }
            oc += rl;
            bi = sp;
            continue;
        }

        // Paste chain starting at `bi`:
        uint8_t ck = WF_TOK_PP_PLACEMARKER;
        uint8_t cl = 0u;
        uint8_t cfl = (uint8_t)(bfls[bi] & BUSTER_WF_PP_SPACE);
        uint32_t cd = 0u;
        if (bk == WF_TOK_PP_PARAM)
        {
            const uint32_t pi = bds[bi];
            const uint32_t as = arg_start[pi];
            const uint32_t al = arg_len[pi];
            if ((bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
            {
                const WfPpTok st = wf_pp_stringify_cold(eng, scratch + as, al, inv_soff, cfl);
                ck = st.kind;
                cl = st.len;
                cd = st.data;
            }
            else if (al > 0u)
            {
                if (al > 1u)
                {
                    const uint32_t pre = al - 1u;
                    if (oc + pre > out_cap)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    memcpy(out_toks + oc, scratch + as, (size_t)pre * sizeof(WfPpTok));
                    out_toks[oc].flags = (uint8_t)((out_toks[oc].flags & ~BUSTER_WF_PP_SPACE) | cfl);
                    oc += pre;
                    cfl = scratch[as + pre].flags & BUSTER_WF_PP_SPACE;
                }
                const WfPpTok* const lt = scratch + as + (al - 1u);
                ck = lt->kind;
                cl = lt->len;
                cd = lt->data;
            }
        }
        else if (bk == WF_TOK_MACRO_IDENT)
        {
            const uint32_t dmid = bds[bi] < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[bds[bi]] : 0u;
            const WfMacro* const dm = dmid != 0u ? wf_pp_get_macro(eng, dmid) : NULL;
            if (dm == NULL || dm->mac_kind != WF_MAC_DYNAMIC || !(dm->dyn_kind == 1u || dm->dyn_kind == 2u || dm->dyn_kind == 6u))
            {
                result = false;
                done = true;
                break;
            }
            WfPpTok dinv = { .flags = cfl, .src_off = inv_soff };
            const WfPpTok dt = wf_pp_eval_dynamic_cold(eng, dm, &dinv);
            ck = dt.kind;
            cl = dt.len;
            cd = dt.data;
        }
        else
        {
            ck = bk;
            cl = bls[bi];
            cd = bds[bi];
        }
        bi += 1u;

        while (bi + 1u < tbn && bks[bi] == WF_TOK_PP_PASTE)
        {
            const uint8_t rbk = bks[bi + 1u];
            uint8_t rk = WF_TOK_PP_PLACEMARKER;
            uint8_t rl = 0u;
            uint32_t rd = 0u;
            uint32_t multi_as = 0u;
            uint32_t multi_al = 0u;
            if (rbk == WF_TOK_PP_PARAM)
            {
                const uint32_t pi = bds[bi + 1u];
                const uint32_t as = arg_start[pi];
                const uint32_t al = arg_len[pi];
                if ((bfls[bi + 1u] & BUSTER_WF_PP_PARAM_STR) != 0u)
                {
                    const WfPpTok st = wf_pp_stringify_cold(eng, scratch + as, al, inv_soff, 0u);
                    rk = st.kind;
                    rl = st.len;
                    rd = st.data;
                }
                else if (al > 0u)
                {
                    rk = scratch[as].kind;
                    rl = scratch[as].len;
                    rd = scratch[as].data;
                    if (al > 1u)
                    {
                        multi_as = as + 1u;
                        multi_al = al - 1u;
                    }
                }
            }
            else if (rbk == WF_TOK_MACRO_IDENT)
            {
                const uint32_t dmid = bds[bi + 1u] < BUSTER_WF_MAX_IDENTS ? eng->macro_of_ident[bds[bi + 1u]] : 0u;
                const WfMacro* const dm = dmid != 0u ? wf_pp_get_macro(eng, dmid) : NULL;
                if (dm == NULL || dm->mac_kind != WF_MAC_DYNAMIC || !(dm->dyn_kind == 1u || dm->dyn_kind == 2u || dm->dyn_kind == 6u))
                {
                    result = false;
                    done = true;
                    break;
                }
                WfPpTok dinv = { .src_off = inv_soff };
                const WfPpTok dt = wf_pp_eval_dynamic_cold(eng, dm, &dinv);
                rk = dt.kind;
                rl = dt.len;
                rd = dt.data;
            }
            else
            {
                rk = rbk;
                rl = bls[bi + 1u];
                rd = bds[bi + 1u];
            }
            bi += 2u;

            if (ck == WF_TOK_PP_PLACEMARKER)
            {
                ck = rk;
                cl = rl;
                cd = rd;
            }
            else if (rk != WF_TOK_PP_PLACEMARKER)
            {
                if (!wf_pp_paste_pair_fast(eng, ck, cl, cd, rk, rl, rd, &ck, &cl, &cd))
                {
                    WfPpTok t_l = { .kind = ck, .len = cl, .flags = cfl, .data = cd, .src_off = inv_soff };
                    WfPpTok t_r = { .kind = rk, .len = rl, .data = rd, .src_off = inv_soff };
                    const WfPpTok res = wf_pp_paste_pair_cold(eng, &t_l, &t_r);
                    ck = res.kind;
                    cl = res.len;
                    cd = res.data;
                }
            }
            if (__builtin_expect(multi_al > 0u, 0))
            {
                const int32_t fin = wf_pp_finalize_pasted_tok(eng, mac->ident_id, &ck, &cl, &cd);
                if (fin < 0)
                {
                    result = false;
                    done = true;
                    break;
                }
                if (fin > 0)
                {
                    if (oc >= out_cap)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    out_toks[oc++] = (WfPpTok){ .kind = ck, .len = cl, .flags = cfl, .hs_len = 0u, .data = cd, .src_off = inv_soff, .hs_off = 0u };
                }
                const bool more_paste = (bi + 1u < tbn && bks[bi] == WF_TOK_PP_PASTE);
                const uint32_t emit_n = more_paste ? (multi_al - 1u) : multi_al;
                if (emit_n > 0u)
                {
                    if (oc + emit_n > out_cap)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    memcpy(out_toks + oc, scratch + multi_as, (size_t)emit_n * sizeof(WfPpTok));
                    oc += emit_n;
                }
                if (more_paste)
                {
                    const WfPpTok* const lt = scratch + multi_as + (multi_al - 1u);
                    ck = lt->kind;
                    cl = lt->len;
                    cfl = lt->flags & BUSTER_WF_PP_SPACE;
                    cd = lt->data;
                }
                else
                {
                    ck = WF_TOK_PP_PLACEMARKER;
                    break;
                }
            }
        }
        if (!done)
        {
            const int32_t fin = wf_pp_finalize_pasted_tok(eng, mac->ident_id, &ck, &cl, &cd);
            if (fin < 0)
            {
                result = false;
                done = true;
                break;
            }
            if (fin > 0)
            {
                if (oc >= out_cap)
                {
                    result = false;
                    done = true;
                    break;
                }
                out_toks[oc++] = (WfPpTok){ .kind = ck, .len = cl, .flags = cfl, .hs_len = 0u, .data = cd, .src_off = inv_soff, .hs_off = 0u };
            }
        }
    }
    if (!done)
    {
        if (oc > oc0 && next_is_lparen)
        {
            const uint8_t lk = out_toks[oc - 1u].kind;
            if ((lk == WF_TOK_IDENT || (lk >= WF_TOK_KW_FIRST && lk <= WF_TOK_KW_LAST)) && wf_pp_id_is_macro_bit(eng, out_toks[oc - 1u].data))
            {
                result = false;
                done = true;
            }
        }
        if (!done)
        {
            if (oc > oc0)
            {
                out_toks[oc0].flags = (uint8_t)((out_toks[oc0].flags & ~BUSTER_WF_PP_SPACE) | (inv_flags & BUSTER_WF_PP_SPACE));
            }
            wf_pp_replay_flat_deps(eng, mid);
            *io_oc = oc;
            result = true;
        }
    }
    return result;
}

BUSTER_WF_COLD
static void wf_pp_emit_or_spill_soa_cold(
    WfEngine* eng, uint8_t* out_k, uint32_t* out_d, uint32_t* io_out_n, uint32_t max_tile, bool* io_spilled,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t n)
{
    uint32_t out_n = *io_out_n;
    uint32_t fit = 0u;
    if (!(*io_spilled) && out_n < max_tile)
    {
        const uint32_t avail = max_tile - out_n;
        fit = n < avail ? n : avail;
        if (fit > 0u)
        {
            wf_soa_copy(out_k + out_n, out_d + out_n, src_k, src_d, fit);
            out_n += fit;
            *io_out_n = out_n;
        }
    }
    if (fit < n)
    {
        *io_spilled = true;
        for (uint32_t i = fit; i < n; i += 1u)
        {
            if (eng->pp_spill_tail < eng->pp_spill_cap)
            {
                eng->pp_spill[eng->pp_spill_tail++] = (WfPpTok){
                    .kind = src_k[i],
                    .len = 0u,
                    .flags = 0u,
                    .hs_len = 0u,
                    .data = src_d[i],
                    .src_off = 0u,
                    .hs_off = 0u,
                };
            }
            else
            {
                wf_fail_cold(eng, "pp spill buffer exhausted");
                break;
            }
        }
    }
}

// Outlined General Case E for Phase 2 (keeps wf_pp_expand_tile_phase2_cold compact in L1I with minimal stack spills!).
BUSTER_WF_WARM_FE
static uint32_t wf_pp_phase2_case_e_cold(
    WfEngine* eng, WfTile* tile, uint32_t start_count, uint32_t split_w, uint32_t count,
    uint32_t in_i, bool is_eof, uint32_t half, uint32_t seg_cap, uint32_t saved_cap,
    WfPpTok* seg_in, WfPpTok* exp_out,
    uint8_t* out_k, uint32_t* out_d, uint32_t* io_out_n, uint32_t max_tile, bool* io_spilled,
    uint32_t* io_dl_cursor, uint32_t* io_last_soff, uint32_t* out_defer_stk_cnt)
{
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;

    uint32_t seg_end = in_i + 1u;
    for (;;)
    {
        if (seg_end < count && kinds[seg_end] == WF_TOK_LPAREN)
        {
            bool closed = false;
            seg_end = wf_pp_skip_balanced_parens(kinds, seg_end, count, &closed);
            if (!closed) break;
            continue;
        }
        if (seg_end < count && kinds[seg_end] == WF_TOK_MACRO_IDENT)
        {
            seg_end += 1u;
            continue;
        }
        break;
    }
    uint32_t out_n = *io_out_n;
    uint32_t dl_cursor = *io_dl_cursor;
    uint32_t last_soff = *io_last_soff;
    const uint32_t seg_base_soff = wf_pp_resolve_inv_soff(eng, tile, start_count, split_w, out_k, out_d, out_n, in_i, count, &dl_cursor, &last_soff);
    const uint32_t seg_n = seg_end - in_i;
    const uint32_t n_in = seg_n < seg_cap ? seg_n : seg_cap;
    for (uint32_t si = 0u; si < n_in; si += 1u)
    {
        const uint32_t ti = in_i + si;
        uint32_t soff = (si == 0u) ? seg_base_soff : last_soff;
        while (dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[dl_cursor] < ti) dl_cursor += 1u;
        if (dl_cursor < tile->dyn_line_count && tile->dyn_line_idx[dl_cursor] == ti)
        {
            soff = tile->dyn_line_off[dl_cursor];
        }
        else if ((kinds[ti] == WF_TOK_STR || (kinds[ti] >= WF_TOK_LPAREN && kinds[ti] <= WF_TOK_INC)) &&
                 datas[ti] >= eng->cur_src_start && datas[ti] < eng->cur_src_end)
        {
            soff = datas[ti];
        }
        if (soff > last_soff) last_soff = soff;
        const uint8_t fl = (si > 0u) ? wf_pp_space_flag_at(eng, tile, ti) : 0u;
        uint32_t td = datas[ti];
        if (kinds[ti] == WF_TOK_PP_NUMBER && td < eng->src_arena_used)
        {
            const uint32_t pl = wf_pp_num_len_from_src(eng->src, td, eng->src_arena_used);
            if (pl > 0u && td + pl <= eng->src_arena_used)
            {
                td = wf_pp_intern_raw(eng, eng->src + td, pl);
            }
        }
        seg_in[si] = (WfPpTok){
            .kind = kinds[ti],
            .len = 0u,
            .flags = fl,
            .hs_len = 0u,
            .data = td,
            .src_off = soff,
            .hs_off = 0u,
        };
    }

    eng->pp_work_cap = half;
    const bool seg_allow_defer = (!is_eof && seg_end == count);
    uint32_t seg_defer = 0u;
    const uint32_t n_out = wf_pp_expand_stream_cold(eng, seg_in, n_in, exp_out, seg_cap, seg_allow_defer, &seg_defer);
    eng->pp_work_cap = saved_cap;

    bool saw_flt = false;
    if (__builtin_expect(!(*io_spilled) && out_n + n_out <= max_tile, 1))
    {
        for (uint32_t ei = 0u; ei < n_out; ei += 1u)
        {
            const uint8_t ek = exp_out[ei].kind;
            if (__builtin_expect(ek == WF_TOK_OTHER || ek == WF_TOK_PP_EMPTY || ek == WF_TOK_PP_PLACEMARKER, 0)) continue;
            out_k[out_n] = ek;
            out_d[out_n] = exp_out[ei].data;
            if (__builtin_expect(ek == WF_TOK_FLOAT, 0)) saw_flt = true;
            out_n += 1u;
        }
    }
    else
    {
        for (uint32_t ei = 0u; ei < n_out; ei += 1u)
        {
            const uint8_t ek = exp_out[ei].kind;
            if (ek == WF_TOK_OTHER || ek == WF_TOK_PP_EMPTY || ek == WF_TOK_PP_PLACEMARKER) continue;
            if (!(*io_spilled) && out_n < max_tile)
            {
                out_k[out_n] = ek;
                out_d[out_n] = exp_out[ei].data;
                if (ek == WF_TOK_FLOAT) saw_flt = true;
                out_n += 1u;
            }
            else
            {
                *io_spilled = true;
                if (eng->pp_spill_tail < eng->pp_spill_cap)
                {
                    eng->pp_spill[eng->pp_spill_tail++] = exp_out[ei];
                }
                else
                {
                    wf_fail_cold(eng, "pp spill buffer exhausted");
                    break;
                }
            }
        }
    }
    if (saw_flt) tile->saw_float = true;
    *io_out_n = out_n;
    *io_dl_cursor = dl_cursor;
    *io_last_soff = last_soff;
    *out_defer_stk_cnt = seg_defer;
    return seg_end;
}

typedef struct WfPhase2State WfPhase2State;
struct WfPhase2State
{
    uint32_t start_count;
    uint32_t split_w;
    uint32_t count;
    uint32_t out_n;
    uint32_t dl_cursor;
    uint32_t last_soff;
    uint32_t defer_stk_cnt;
    uint32_t defer_raw_pos;
    uint32_t half;
    uint32_t seg_cap;
    uint32_t saved_cap;
    WfPpTok* seg_in;
    WfPpTok* exp_out;
    uint8_t* out_k;
    uint32_t* out_d;
    bool is_eof;
    bool defer_raw;
    bool spilled;
};

static inline __attribute__((always_inline)) void wf_soa_copy_le16_or_large(
    uint8_t* dst_k, uint32_t* dst_d,
    const uint8_t* src_k, const uint32_t* src_d, uint32_t n)
{
    if (__builtin_expect(n <= 16u, 1))
    {
        const __mmask16 km = (n == 16u) ? ~(__mmask16)0 : (__mmask16)((1u << n) - 1u);
        _mm_mask_storeu_epi8(dst_k, km, _mm_maskz_loadu_epi8(km, src_k));
        _mm512_mask_storeu_epi32(dst_d, km, _mm512_maskz_loadu_epi32(km, src_d));
    }
    else
    {
        wf_soa_copy_large(dst_k, dst_d, src_k, src_d, n);
    }
}

// Outlined handler for non-trivial macro stops (~15% of stops: lazy, chained singles, dynamic, D2, paste9, Case E).
// Keeps wf_pp_expand_tile_phase2_cold < 2 KB in L1I/Op-Cache with zero stack spills in the streaming hot loop!
BUSTER_WF_WARM_FE
static __attribute__((noinline)) uint32_t wf_pp_phase2_slow_stop_cold(
    WfEngine* eng, WfPhase2State* st, uint32_t mid, uint32_t in_i)
{
    uint32_t result;
    bool done = false;
    WfTile* const tile = eng->tile;
    const uint32_t count = st->count;
    const uint32_t start_count = st->start_count;
    const uint32_t split_w = st->split_w;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t mac_gen = eng->pp_macro_gen;
    const uint32_t max_tile = BUSTER_WF_TILE_MAX - 64u;
    const uint32_t out_cap = max_tile;
    uint8_t* const out_k = st->out_k;
    uint32_t* const out_d = st->out_d;
    uint32_t out_n = st->out_n;
    bool spilled = st->spilled;
    const bool is_eof = st->is_eof;

    if (__builtin_expect(mid == 0u, 0))
    {
        if (__builtin_expect(!spilled && out_n < out_cap, 1))
        {
            out_k[out_n] = WF_TOK_IDENT;
            out_d[out_n] = datas[in_i];
            out_n += 1u;
        }
        else
        {
            const uint8_t sk = WF_TOK_IDENT;
            const uint32_t sd = datas[in_i];
            wf_pp_emit_or_spill_soa_cold(eng, out_k, out_d, &out_n, max_tile, &spilled, &sk, &sd, 1u);
        }
        st->out_n = out_n;
        st->spilled = spilled;
        result = in_i + 1u;
    }
    else
    {
        WfMacro* const mac = wf_pp_get_macro(eng, mid);

        // Ultra-fast lane for >70% of p2_slow_stop calls: 1- or 2-param non-variadic cm==1/7/8 macro with 1-token args & tbn<=32!
        // Hits ZYDIS_DEFINITION, ZYDIS_FILTER, str8_lit_comp, str8_lit, ZYDIS_MAKE_SHORTSTRING, s, scratch_end, OffsetOf, ALWAYS...
        if (__builtin_expect(mac->mac_kind == WF_MAC_FUNC && !spilled && in_i + 3u < count && kinds[in_i + 1u] == WF_TOK_LPAREN &&
                             (mac->flags & BUSTER_WF_MAC_VARIADIC) == 0u &&
                             (mac->cached_has_flt & (BUSTER_WF_CF_DYN | BUSTER_WF_CF_STR)) == 0u, 1))
        {
            const uint8_t cm = mac->cached_mode;
            const uint32_t np = mac->param_count;
            if (__builtin_expect((cm == 1u || cm == 7u || cm == 8u) && (np == 1u || np == 2u) &&
                                 wf_pp_plan_valid(eng, mid, mac, mac_gen), 1))
            {
                const uint32_t tbs = (cm >= 7u) ? mac->param_start : mac->tok_start;
                const uint32_t tbn = (cm >= 7u) ? ((uint32_t)mac->cached_need + (uint32_t)mac->cached_pad) : mac->tok_count;
                if (__builtin_expect(tbn > 0u && tbn <= 32u && out_n + tbn <= out_cap && tbs + 32u <= eng->pp_tok_cap, 1))
                {
                    bool fast_ok = false;
                    uint8_t ak[2];
                    uint32_t ad[2];
                    uint32_t next_i = 0u;
                    if (np == 1u)
                    {
                        if (__builtin_expect(kinds[in_i + 3u] == WF_TOK_RPAREN, 1))
                        {
                            const uint8_t k0 = kinds[in_i + 2u];
                            if (__builtin_expect(k0 != WF_TOK_LPAREN && k0 != WF_TOK_RPAREN && k0 != WF_TOK_COMMA && k0 != WF_TOK_MACRO_IDENT, 1))
                            {
                                ak[0] = k0;
                                ad[0] = datas[in_i + 2u];
                                next_i = in_i + 4u;
                                fast_ok = true;
                            }
                        }
                    }
                    else if (__builtin_expect(in_i + 5u < count && kinds[in_i + 3u] == WF_TOK_COMMA && kinds[in_i + 5u] == WF_TOK_RPAREN, 1))
                    {
                        const uint8_t k0 = kinds[in_i + 2u];
                        const uint8_t k1 = kinds[in_i + 4u];
                        if (__builtin_expect(k0 != WF_TOK_LPAREN && k0 != WF_TOK_RPAREN && k0 != WF_TOK_COMMA && k0 != WF_TOK_MACRO_IDENT &&
                                             k1 != WF_TOK_LPAREN && k1 != WF_TOK_RPAREN && k1 != WF_TOK_COMMA && k1 != WF_TOK_MACRO_IDENT, 1))
                        {
                            ak[0] = k0;
                            ad[0] = datas[in_i + 2u];
                            ak[1] = k1;
                            ad[1] = datas[in_i + 4u];
                            next_i = in_i + 6u;
                            fast_ok = true;
                        }
                    }
                    if (__builtin_expect(fast_ok, 1))
                    {
                        if (cm >= 7u) wf_pp_replay_flat_deps(eng, mid);
                        const uint8_t* const bks = eng->pp_tok_kind + tbs;
                        const uint32_t* const bds = eng->pp_tok_data + tbs;
                        uint32_t pm = 0u;
                        if (tbn <= 16u)
                        {
                            const __m128i vk = _mm_loadu_si128((const __m128i*)bks);
                            _mm_storeu_si128((__m128i*)(out_k + out_n), vk);
                            _mm512_storeu_si512((void*)(out_d + out_n), _mm512_loadu_si512((const void*)bds));
                            pm = (uint32_t)_mm_cmpeq_epi8_mask(vk, _mm_set1_epi8((char)WF_TOK_PP_PARAM));
                        }
                        else
                        {
                            const __m256i vk = _mm256_loadu_si256((const __m256i*)bks);
                            _mm256_storeu_si256((__m256i*)(out_k + out_n), vk);
                            _mm512_storeu_si512((void*)(out_d + out_n), _mm512_loadu_si512((const void*)bds));
                            _mm512_storeu_si512((void*)(out_d + out_n + 16u), _mm512_loadu_si512((const void*)(bds + 16u)));
                            pm = (uint32_t)_mm256_cmpeq_epi8_mask(vk, _mm256_set1_epi8((char)WF_TOK_PP_PARAM));
                        }
                        pm &= (tbn == 32u) ? ~0u : ((1u << tbn) - 1u);
                        while (pm != 0u)
                        {
                            const uint32_t k = (uint32_t)__builtin_ctz(pm);
                            pm &= pm - 1u;
                            const uint32_t pi = bds[k];
                            out_k[out_n + k] = ak[pi];
                            out_d[out_n + k] = ad[pi];
                        }
                        if (__builtin_expect((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u ||
                                             ak[0] == WF_TOK_FLOAT || (np == 2u && ak[1] == WF_TOK_FLOAT), 0))
                        {
                            tile->saw_float = true;
                        }
                        const uint32_t pkind = cm == 7u ? WF_CMAC_FUNC_D2_FLAT7
                                             : (cm == 8u ? WF_CMAC_FUNC_D2_FLAT8 : WF_CMAC_FUNC_D2_PLAIN);
                        wf_census_mac_stop(eng, pkind, tbn);
                        st->out_n = out_n + tbn;
                        st->spilled = false;
                        result = next_i;
                        done = true;
                    }
                }
            }
        }
        if (!done)
        {
            // Fast Case A+B: WF_MAC_EMPTY (1) + plain/chained WF_MAC_SINGLE (2):
            if (mac->mac_kind <= WF_MAC_SINGLE)
            {
                const WfMacro* const term = wf_pp_resolve_single_fast(eng, mac);
                if (term != NULL)
                {
                    const uint32_t out_inc = (uint32_t)(term->mac_kind - 1u);
                    wf_census_mac_stop(eng, out_inc == 0u ? WF_CMAC_EMPTY : WF_CMAC_SINGLE, out_inc);
                    if (__builtin_expect(!spilled && out_n < out_cap, 1))
                    {
                        out_k[out_n] = term->single_kind;
                        out_d[out_n] = term->single_data;
                        if (__builtin_expect(term->single_kind == WF_TOK_FLOAT, 0)) tile->saw_float = true;
                        out_n += out_inc;
                    }
                    else if (out_inc != 0u)
                    {
                        const uint8_t sk = term->single_kind;
                        const uint32_t sd = term->single_data;
                        wf_pp_emit_or_spill_soa_cold(eng, out_k, out_d, &out_n, max_tile, &spilled, &sk, &sd, 1u);
                    }
                    st->out_n = out_n;
                    st->spilled = spilled;
                    result = in_i + 1u;
                    done = true;
                }
            }
            if (!done)
            {
                // Fast Case C0: pre-flattened position-independent WF_MAC_OBJECT / chained WF_MAC_SINGLE (cached_mode == 5u):
                if ((mac->mac_kind == WF_MAC_OBJECT || mac->mac_kind == WF_MAC_SINGLE) &&
                    mac->cached_mode == 5u && wf_pp_plan_valid(eng, mid, mac, mac_gen))
                {
                    const uint32_t fn = (uint32_t)mac->cached_need;
                    if (__builtin_expect(!spilled && out_n + fn <= out_cap, 1))
                    {
                        wf_pp_replay_flat_deps(eng, mid);
                        wf_census_mac_stop(eng, WF_CMAC_OBJ_FLAT, fn);
                        if (fn > 0u)
                        {
                            const uint32_t fs = mac->param_start;
                            wf_soa_copy(out_k + out_n, out_d + out_n,
                                        eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                            out_n += fn;
                        }
                        if ((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) tile->saw_float = true;
                        st->out_n = out_n;
                        st->spilled = spilled;
                        result = in_i + 1u;
                        done = true;
                    }
                }
                if (!done)
                {
                    // Fast Case A2: direct WF_MAC_DYNAMIC (__LINE__, __FILE__, __COUNTER__, ...):
                    if (mac->mac_kind == WF_MAC_DYNAMIC && !spilled && out_n < out_cap)
                    {
                        const uint32_t inv_soff = wf_pp_resolve_inv_soff(eng, tile, start_count, split_w, out_k, out_d, out_n, in_i, count, &st->dl_cursor, &st->last_soff);
                        const uint32_t on0 = out_n;
                        out_n = wf_pp_emit_plain_obj(eng, mac, inv_soff, out_k, out_d, out_n);
                        wf_census_mac_stop(eng, WF_CMAC_DYNAMIC, out_n - on0);
                        st->out_n = out_n;
                        st->spilled = spilled;
                        result = in_i + 1u;
                    }
                    else
                    {
                        // Fast Case C: plain multi-token object-like macro:
                        if (mac->mac_kind == WF_MAC_OBJECT && (mac->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u && mac->tok_count <= 32u)
                        {
                            const uint32_t bs = mac->tok_start;
                            const uint32_t bn = mac->tok_count;
                            const uint8_t* const bks = eng->pp_tok_kind + bs;
                            const uint32_t* const bds = eng->pp_tok_data + bs;
                            if (__builtin_expect(!wf_pp_plan_valid(eng, mid, mac, mac_gen), 0)) wf_pp_classify_plain_body_cold(eng, mac, mac_gen);
                            const uint8_t cm = mac->cached_mode;
                            if ((cm <= 2u || cm == 5u) && !spilled && out_n + (uint32_t)mac->cached_need <= out_cap)
                            {
                                const uint32_t on0 = out_n;
                                if (cm == 1u)
                                {
                                    wf_soa_copy(out_k + out_n, out_d + out_n, bks, bds, bn);
                                    out_n += bn;
                                }
                                else if (cm == 5u)
                                {
                                    wf_pp_replay_flat_deps(eng, mid);
                                    const uint32_t fn = (uint32_t)mac->cached_need;
                                    if (fn > 0u)
                                    {
                                        const uint32_t fs = mac->param_start;
                                        wf_soa_copy(out_k + out_n, out_d + out_n,
                                                    eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                                        out_n += fn;
                                    }
                                }
                                else
                                {
                                    const uint32_t inv_soff = wf_pp_resolve_inv_soff(eng, tile, start_count, split_w, out_k, out_d, out_n, in_i, count, &st->dl_cursor, &st->last_soff);
                                    for (uint32_t bi = 0u; bi < bn; bi += 1u)
                                    {
                                        const uint8_t bk = bks[bi];
                                        if ((bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST)) &&
                                            bds[bi] != mac->ident_id && wf_pp_id_is_macro_bit(eng, bds[bi]))
                                        {
                                            out_n = wf_pp_emit_plain_obj(eng, &eng->macros[eng->macro_of_ident[bds[bi]]], inv_soff, out_k, out_d, out_n);
                                        }
                                        else
                                        {
                                            out_k[out_n] = bk;
                                            out_d[out_n] = bds[bi];
                                            out_n += 1u;
                                        }
                                    }
                                }
                                wf_census_mac_stop(eng, cm == 5u ? WF_CMAC_OBJ_FLAT : WF_CMAC_OBJ_PLAIN, out_n - on0);
                                if ((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) tile->saw_float = true;
                                st->out_n = out_n;
                                st->spilled = spilled;
                                result = in_i + 1u;
                                done = true;
                            }
                        }
                        if (!done)
                        {
                            // Fast Case C1: lazily pre-flatten any remaining complex WF_MAC_OBJECT or chained WF_MAC_SINGLE once per mac_gen:
                            if ((mac->mac_kind == WF_MAC_OBJECT || mac->mac_kind == WF_MAC_SINGLE) &&
                                !(mac->cached_mode == 6u && wf_pp_plan_valid(eng, mid, mac, mac_gen)) && !spilled)
                            {
                                if (wf_pp_try_cache_flat_obj_cold(eng, mac, mac_gen, st->half))
                                {
                                    const uint32_t fn = (uint32_t)mac->cached_need;
                                    if (out_n + fn <= out_cap)
                                    {
                                        wf_census_mac_stop(eng, WF_CMAC_OBJ_FLAT, fn);
                                        if (fn > 0u)
                                        {
                                            const uint32_t fs = mac->param_start;
                                            wf_soa_copy(out_k + out_n, out_d + out_n,
                                                        eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                                            out_n += fn;
                                        }
                                        if ((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) tile->saw_float = true;
                                        st->out_n = out_n;
                                        st->spilled = spilled;
                                        result = in_i + 1u;
                                        done = true;
                                    }
                                }
                            }
                            if (!done)
                            {
                                // Fast Case D: function-like macro non-call, EMPTY body, D1b zero-param-use, or D2/WfMacPlan 0..12-param:
                                if (mac->mac_kind == WF_MAC_FUNC)
                                {
                                    if (in_i + 1u == count)
                                    {
                                        if (!is_eof)
                                        {
                                            st->defer_raw = true;
                                            st->defer_raw_pos = in_i;
                                            st->out_n = out_n;
                                            st->spilled = spilled;
                                            result = UINT32_MAX;
                                            done = true;
                                        }
                                        else
                                        {
                                            if (!spilled && out_n < out_cap)
                                            {
                                                out_k[out_n] = wf_pp_base_kind_for_id(mac->ident_id);
                                                out_d[out_n] = datas[in_i];
                                                out_n += 1u;
                                                st->out_n = out_n;
                                                st->spilled = spilled;
                                                result = in_i + 1u;
                                                done = true;
                                            }
                                        }
                                    }
                                    if (!done)
                                    {
                                        const uint8_t nk = (in_i + 1u < count) ? kinds[in_i + 1u] : WF_TOK_EOF;
                                        if (in_i + 1u < count && nk != WF_TOK_LPAREN && nk != WF_TOK_MACRO_IDENT)
                                        {
                                            if (!spilled && out_n < out_cap)
                                            {
                                                out_k[out_n] = wf_pp_base_kind_for_id(mac->ident_id);
                                                out_d[out_n] = datas[in_i];
                                                out_n += 1u;
                                                st->out_n = out_n;
                                                st->spilled = spilled;
                                                result = in_i + 1u;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (mac->tok_count == 0u && nk == WF_TOK_LPAREN)
                                            {
                                                bool closed = false;
                                                const uint32_t after = wf_pp_skip_balanced_parens(kinds, in_i + 1u, count, &closed);
                                                if (closed)
                                                {
                                                    wf_census_mac_stop(eng, WF_CMAC_FUNC_EMPTY, 0u);
                                                    st->out_n = out_n;
                                                    st->spilled = spilled;
                                                    result = after;
                                                    done = true;
                                                }
                                                else
                                                {
                                                    if (!is_eof)
                                                    {
                                                        st->defer_raw = true;
                                                        st->defer_raw_pos = in_i;
                                                        st->out_n = out_n;
                                                        st->spilled = spilled;
                                                        result = UINT32_MAX;
                                                        done = true;
                                                    }
                                                }
                                            }
                                            if (!done)
                                            {
                                                // Fast Case D1b: zero-param-use function-like macro:
                                                if (nk == WF_TOK_LPAREN && (mac->flags & (BUSTER_WF_MAC_USES_PARAMS | BUSTER_WF_MAC_HAS_PASTE)) == 0u &&
                                                    mac->tok_count > 0u && mac->tok_count <= 32u)
                                                {
                                                    const uint32_t bs = mac->tok_start;
                                                    const uint32_t bn = mac->tok_count;
                                                    const uint8_t* const bks = eng->pp_tok_kind + bs;
                                                    const uint32_t* const bds = eng->pp_tok_data + bs;
                                                    if (__builtin_expect(!wf_pp_plan_valid(eng, mid, mac, mac_gen), 0)) wf_pp_classify_plain_body_cold(eng, mac, mac_gen);
                                                    const uint8_t cm = mac->cached_mode;
                                                    if (cm <= 2u || cm == 5u)
                                                    {
                                                        bool closed = false;
                                                        const uint32_t after = wf_pp_skip_balanced_parens(kinds, in_i + 1u, count, &closed);
                                                        if (!closed)
                                                        {
                                                            if (!is_eof)
                                                            {
                                                                st->defer_raw = true;
                                                                st->defer_raw_pos = in_i;
                                                                st->out_n = out_n;
                                                                st->spilled = spilled;
                                                                result = UINT32_MAX;
                                                                done = true;
                                                            }
                                                        }
                                                        else if (!spilled && out_n + (uint32_t)mac->cached_need <= out_cap)
                                                        {
                                                            const uint32_t on0 = out_n;
                                                            if (cm == 1u)
                                                            {
                                                                wf_soa_copy(out_k + out_n, out_d + out_n, bks, bds, bn);
                                                                out_n += bn;
                                                            }
                                                            else if (cm == 5u)
                                                            {
                                                                wf_pp_replay_flat_deps(eng, mid);
                                                                const uint32_t fn = (uint32_t)mac->cached_need;
                                                                if (fn > 0u)
                                                                {
                                                                    const uint32_t fs = mac->param_start;
                                                                    wf_soa_copy(out_k + out_n, out_d + out_n,
                                                                                eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                                                                    out_n += fn;
                                                                }
                                                            }
                                                            else
                                                            {
                                                                const uint32_t inv_soff = wf_pp_resolve_inv_soff(eng, tile, start_count, split_w, out_k, out_d, out_n, in_i, count, &st->dl_cursor, &st->last_soff);
                                                                for (uint32_t bi = 0u; bi < bn; bi += 1u)
                                                                {
                                                                    const uint8_t bk = bks[bi];
                                                                    if ((bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST)) &&
                                                                        bds[bi] != mac->ident_id && wf_pp_id_is_macro_bit(eng, bds[bi]))
                                                                    {
                                                                        out_n = wf_pp_emit_plain_obj(eng, &eng->macros[eng->macro_of_ident[bds[bi]]], inv_soff, out_k, out_d, out_n);
                                                                    }
                                                                    else
                                                                    {
                                                                        out_k[out_n] = bk;
                                                                        out_d[out_n] = bds[bi];
                                                                        out_n += 1u;
                                                                    }
                                                                }
                                                            }
                                                            wf_census_mac_stop(eng, WF_CMAC_FUNC_D1B, out_n - on0);
                                                            if ((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) tile->saw_float = true;
                                                            st->out_n = out_n;
                                                            st->spilled = spilled;
                                                            result = after;
                                                            done = true;
                                                        }
                                                    }
                                                }
                                                if (!done)
                                                {
                                                    // Fast Case D2 / WfMacPlan: 0..12-param:
                                                    if (nk == WF_TOK_LPAREN &&
                                                        !wf_pp_mac_has_va_paste(eng, mac) &&
                                                        mac->param_count <= 12u && mac->tok_count > 0u && mac->tok_count <= 256u)
                                                    {
                                                        if (__builtin_expect(!wf_pp_plan_valid(eng, mid, mac, mac_gen), 0)) wf_pp_classify_func_d2_cold(eng, mac, mac_gen, true);
                                                        const uint8_t cm = mac->cached_mode;
                                                        const bool is_var = (mac->flags & BUSTER_WF_MAC_VARIADIC) != 0u;
                                                        const uint32_t fixed_params = (is_var && mac->param_count > 0u) ? (uint32_t)(mac->param_count - 1u) : (uint32_t)mac->param_count;
                                                        if (cm == 4u)
                                                        {
                                                            const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
                                                            const __m512i vlp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
                                                            const __m512i vrp = _mm512_set1_epi8((char)WF_TOK_RPAREN);
                                                            const __m512i vcm = _mm512_set1_epi8((char)WF_TOK_COMMA);
                                                            uint32_t ai = in_i + 2u;
                                                            uint32_t dp = 1u;
                                                            uint32_t argc = 0u;
                                                            bool closed = false;
                                                            bool clean_args = true;
                                                            while (ai < count)
                                                            {
                                                                const uint32_t rem = count - ai;
                                                                const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
                                                                const __m512i vk = _mm512_maskz_loadu_epi8(rm, kinds + ai);
                                                                const uint64_t m_rp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vrp);
                                                                const uint64_t m_lp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vlp);
                                                                const uint64_t m_cm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vcm);
                                                                const uint64_t m_mi = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vmac);
                                                                if (dp == 1u && m_rp != 0u)
                                                                {
                                                                    const uint32_t rp_off = (uint32_t)__builtin_ctzll(m_rp);
                                                                    const uint64_t before_rp = (UINT64_C(1) << rp_off) - 1u;
                                                                    if (__builtin_expect(((m_lp | m_mi) & before_rp) == 0u, 1))
                                                                    {
                                                                        const uint32_t ncommas = (uint32_t)__builtin_popcountll(m_cm & before_rp);
                                                                        if (!is_var)
                                                                        {
                                                                            argc += ncommas;
                                                                        }
                                                                        else
                                                                        {
                                                                            const uint32_t rem_fp = fixed_params > argc ? (fixed_params - argc) : 0u;
                                                                            argc += (ncommas < rem_fp ? ncommas : rem_fp);
                                                                        }
                                                                        ai += rp_off;
                                                                        closed = true;
                                                                        break;
                                                                    }
                                                                }
                                                                uint64_t m_ev = m_lp | m_rp | m_cm | m_mi;
                                                                while (m_ev != 0u)
                                                                {
                                                                    const uint32_t eo = (uint32_t)__builtin_ctzll(m_ev);
                                                                    m_ev &= m_ev - 1u;
                                                                    const uint64_t bit = UINT64_C(1) << eo;
                                                                    if ((m_lp & bit) != 0u) dp += 1u;
                                                                    else if ((m_rp & bit) != 0u)
                                                                    {
                                                                        dp -= 1u;
                                                                        if (dp == 0u) { ai += eo; closed = true; break; }
                                                                    }
                                                                    else if ((m_cm & bit) != 0u)
                                                                    {
                                                                        if (dp == 1u && (!is_var || argc < fixed_params)) argc += 1u;
                                                                    }
                                                                    else { clean_args = false; break; }
                                                                }
                                                                if (closed || !clean_args) break;
                                                                ai += (rem < 64u ? rem : 64u);
                                                            }
                                                            if (!closed && clean_args)
                                                            {
                                                                if (!is_eof)
                                                                {
                                                                    st->defer_raw = true;
                                                                    st->defer_raw_pos = in_i;
                                                                    st->out_n = out_n;
                                                                    st->spilled = spilled;
                                                                    result = UINT32_MAX;
                                                                    done = true;
                                                                }
                                                            }
                                                            else if (closed && clean_args)
                                                            {
                                                                const bool arity_ok = is_var
                                                                                          ? (mac->param_count <= 1u || argc + 1u == mac->param_count || argc + 1u == fixed_params)
                                                                                          : ((mac->param_count == 0u) ? (argc == 0u && ai == in_i + 2u) : (argc + 1u == mac->param_count));
                                                                if (arity_ok)
                                                                {
                                                                    wf_pp_replay_flat_deps(eng, mid);
                                                                    wf_census_mac_stop(eng, WF_CMAC_FUNC_WRAP_EMPTY, 0u);
                                                                    st->out_n = out_n;
                                                                    st->spilled = spilled;
                                                                    result = ai + 1u;
                                                                    done = true;
                                                                }
                                                            }
                                                        }
                                                        else if (cm <= 2u || cm == 7u || cm == 8u || cm == 9u)
                                                        {
                                                            const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
                                                            const __m512i vlp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
                                                            const __m512i vrp = _mm512_set1_epi8((char)WF_TOK_RPAREN);
                                                            const __m512i vcm = _mm512_set1_epi8((char)WF_TOK_COMMA);
                                                            uint32_t arg_s[12];
                                                            uint32_t arg_e[12];
                                                            uint32_t argc = 0u;
                                                            uint32_t dp = 1u;
                                                            bool has_complex_arg_mac = false;
                                                            bool has_simple_arg_mac = false;
                                                            bool arg_has_dyn = false;
                                                            bool arg_has_flt = false;
                                                            uint32_t arg_extra = 0u;
                                                            bool closed = false;
                                                            uint32_t ai = in_i + 2u;
                                                            arg_s[0] = ai;
                                                            while (ai < count)
                                                            {
                                                                const uint32_t rem = count - ai;
                                                                const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
                                                                const __m512i vk = _mm512_maskz_loadu_epi8(rm, kinds + ai);
                                                                const uint64_t m_rp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vrp);
                                                                const uint64_t m_lp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vlp);
                                                                const uint64_t m_cm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vcm);
                                                                const uint64_t m_mi = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, vmac);
                                                                if (dp == 1u && m_rp != 0u)
                                                                {
                                                                    const uint32_t rp_off = (uint32_t)__builtin_ctzll(m_rp);
                                                                    const uint64_t before_rp = (UINT64_C(1) << rp_off) - 1u;
                                                                    if (__builtin_expect(((m_lp | m_mi) & before_rp) == 0u, 1))
                                                                    {
                                                                        uint64_t cb = m_cm & before_rp;
                                                                        while (cb != 0u)
                                                                        {
                                                                            if (is_var && argc >= fixed_params) break;
                                                                            const uint32_t co = (uint32_t)__builtin_ctzll(cb);
                                                                            cb &= cb - 1u;
                                                                            const uint32_t pos = ai + co;
                                                                            if (argc < 12u) arg_e[argc] = pos;
                                                                            argc += 1u;
                                                                            if (argc < 12u) arg_s[argc] = pos + 1u;
                                                                        }
                                                                        ai += rp_off;
                                                                        closed = true;
                                                                        break;
                                                                    }
                                                                }
                                                                uint64_t m_ev = m_lp | m_rp | m_cm | m_mi;
                                                                while (m_ev != 0u)
                                                                {
                                                                    const uint32_t eo = (uint32_t)__builtin_ctzll(m_ev);
                                                                    m_ev &= m_ev - 1u;
                                                                    const uint32_t pos = ai + eo;
                                                                    const uint64_t bit = UINT64_C(1) << eo;
                                                                    if ((m_lp & bit) != 0u) dp += 1u;
                                                                    else if ((m_rp & bit) != 0u)
                                                                    {
                                                                        dp -= 1u;
                                                                        if (dp == 0u) { ai = pos; closed = true; break; }
                                                                    }
                                                                    else if ((m_cm & bit) != 0u)
                                                                    {
                                                                        if (dp == 1u && (!is_var || argc < fixed_params))
                                                                        {
                                                                            if (argc < 12u) arg_e[argc] = pos;
                                                                            argc += 1u;
                                                                            if (argc < 12u) arg_s[argc] = pos + 1u;
                                                                        }
                                                                    }
                                                                    else
                                                                    {
                                                                        const uint32_t amid = eng->macro_of_ident[datas[pos]];
                                                                        if (amid != 0u)
                                                                        {
                                                                            if (cm != 8u)
                                                                            {
                                                                                uint32_t sub_n = 0u;
                                                                                if (wf_pp_plain_obj_toks(eng, amid, 0u, &sub_n, &arg_has_flt))
                                                                                {
                                                                                    has_simple_arg_mac = true;
                                                                                    if (eng->macros[amid].mac_kind == WF_MAC_DYNAMIC) arg_has_dyn = true;
                                                                                    if (sub_n > 1u) arg_extra += sub_n - 1u;
                                                                                }
                                                                                else has_complex_arg_mac = true;
                                                                            }
                                                                            else
                                                                            {
                                                                                const WfMacro* const am = wf_pp_get_macro(eng, amid);
                                                                                if (am->mac_kind == WF_MAC_EMPTY ||
                                                                                    (wf_pp_single_is_plain(eng, am) && am->single_kind != WF_TOK_COMMA))
                                                                                {
                                                                                    has_simple_arg_mac = true;
                                                                                    if (am->mac_kind == WF_MAC_SINGLE && am->single_kind == WF_TOK_FLOAT) arg_has_flt = true;
                                                                                }
                                                                                else has_complex_arg_mac = true;
                                                                            }
                                                                        }
                                                                        else has_complex_arg_mac = true;
                                                                    }
                                                                }
                                                                if (closed) break;
                                                                ai += (rem < 64u ? rem : 64u);
                                                            }
                                                            if (!closed)
                                                            {
                                                                if (!is_eof)
                                                                {
                                                                    st->defer_raw = true;
                                                                    st->defer_raw_pos = in_i;
                                                                    st->out_n = out_n;
                                                                    st->spilled = spilled;
                                                                    result = UINT32_MAX;
                                                                    done = true;
                                                                }
                                                            }
                                                            else
                                                            {
                                                                if (argc < 12u) arg_e[argc] = ai;
                                                                bool arity_ok = false;
                                                                if (is_var)
                                                                {
                                                                    if (mac->param_count == 1u || argc + 1u == mac->param_count) arity_ok = true;
                                                                    else if (argc + 1u == fixed_params && fixed_params < 12u)
                                                                    {
                                                                        arg_s[fixed_params] = ai;
                                                                        arg_e[fixed_params] = ai;
                                                                        arity_ok = true;
                                                                    }
                                                                }
                                                                else
                                                                {
                                                                    arity_ok = (mac->param_count == 0u) ? (argc == 0u && ai == in_i + 2u) : (argc + 1u == mac->param_count);
                                                                }
                                                                const uint32_t max_need = (uint32_t)mac->cached_need + (uint32_t)mac->cached_pad * ((ai - (in_i + 2u)) + arg_extra);
                                                                if (arity_ok && !has_complex_arg_mac && !spilled && out_n + max_need <= out_cap)
                                                                {
                                                                    const bool need_soff = (cm == 2u || arg_has_dyn || ((mac->cached_has_flt & BUSTER_WF_CF_DYN) != 0u));
                                                                    const uint32_t inv_soff = need_soff
                                                                                                  ? wf_pp_resolve_inv_soff(eng, tile, start_count, split_w, out_k, out_d, out_n, in_i, count, &st->dl_cursor, &st->last_soff)
                                                                                                  : st->last_soff;
                                                                    if (cm == 9u)
                                                                    {
                                                                        const uint32_t on0 = out_n;
                                                                        if (wf_pp_exec_paste_template_cold(eng, tile, mac, mid, arg_s, arg_e, has_simple_arg_mac, arg_has_flt,
                                                                                                           inv_soff, ai + 1u, out_k, out_d, &out_n, out_cap))
                                                                        {
                                                                            wf_census_mac_stop(eng, WF_CMAC_FUNC_D2_PASTE9, out_n - on0);
                                                                            st->out_n = out_n;
                                                                            st->spilled = spilled;
                                                                            result = ai + 1u;
                                                                            done = true;
                                                                        }
                                                                    }
                                                                    else
                                                                    {
                                                                        if (cm >= 7u) wf_pp_replay_flat_deps(eng, mid);
                                                                        const uint32_t on0 = out_n;
                                                                        const uint32_t tbs = (cm >= 7u) ? mac->param_start : mac->tok_start;
                                                                        const uint32_t tbn = (cm >= 7u) ? ((uint32_t)mac->cached_need + (uint32_t)mac->cached_pad) : mac->tok_count;
                                                                        const uint8_t* const bks = eng->pp_tok_kind + tbs;
                                                                        const uint8_t* const bfls = eng->pp_tok_flags + tbs;
                                                                        const uint32_t* const bds = eng->pp_tok_data + tbs;
                                                                        bool has_flt = ((mac->cached_has_flt & BUSTER_WF_CF_FLT) != 0u) || arg_has_flt;
                                                                        if (__builtin_expect(cm != 2u && !has_simple_arg_mac && (mac->cached_has_flt & BUSTER_WF_CF_DYN) == 0u, 1))
                                                                        {
                                                                            const __m512i vparam = _mm512_set1_epi8((char)WF_TOK_PP_PARAM);
                                                                            uint32_t from = 0u;
                                                                            for (uint32_t b = 0u; b < tbn; b += 64u)
                                                                            {
                                                                                const uint32_t rem = tbn - b;
                                                                                const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
                                                                                uint64_t at = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, _mm512_maskz_loadu_epi8(rm, bks + b), vparam);
                                                                                while (at != 0u)
                                                                                {
                                                                                    const uint32_t k = b + (uint32_t)__builtin_ctzll(at);
                                                                                    at &= at - 1u;
                                                                                    if (k > from)
                                                                                    {
                                                                                        const uint32_t rl = k - from;
                                                                                        wf_soa_copy(out_k + out_n, out_d + out_n, bks + from, bds + from, rl);
                                                                                        out_n += rl;
                                                                                    }
                                                                                    const uint32_t pi = bds[k];
                                                                                    const uint32_t as = arg_s[pi];
                                                                                    const uint32_t ae = arg_e[pi];
                                                                                    if (__builtin_expect((bfls[k] & BUSTER_WF_PP_PARAM_STR) != 0u, 0))
                                                                                    {
                                                                                        const uint32_t soff = wf_pp_stringify_soa_cold(eng, tile, as, ae);
                                                                                        out_k[out_n] = WF_TOK_STR;
                                                                                        out_d[out_n] = soff;
                                                                                        out_n += 1u;
                                                                                    }
                                                                                    else if (ae > as)
                                                                                    {
                                                                                        const uint32_t al = ae - as;
                                                                                        wf_soa_copy(out_k + out_n, out_d + out_n, kinds + as, datas + as, al);
                                                                                        out_n += al;
                                                                                    }
                                                                                    from = k + 1u;
                                                                                }
                                                                            }
                                                                            if (tbn > from)
                                                                            {
                                                                                const uint32_t rl = tbn - from;
                                                                                wf_soa_copy(out_k + out_n, out_d + out_n, bks + from, bds + from, rl);
                                                                                out_n += rl;
                                                                            }
                                                                        }
                                                                        else
                                                                        {
                                                                            uint32_t bi = 0u;
                                                                            while (bi < tbn)
                                                                            {
                                                                                const uint8_t bk = bks[bi];
                                                                                if (bk == WF_TOK_PP_PARAM)
                                                                                {
                                                                                    const uint32_t pi = bds[bi];
                                                                                    const uint32_t as = arg_s[pi];
                                                                                    const uint32_t ae = arg_e[pi];
                                                                                    if ((bfls[bi] & BUSTER_WF_PP_PARAM_STR) != 0u)
                                                                                    {
                                                                                        const uint32_t soff = wf_pp_stringify_soa_cold(eng, tile, as, ae);
                                                                                        out_k[out_n] = WF_TOK_STR;
                                                                                        out_d[out_n] = soff;
                                                                                        out_n += 1u;
                                                                                        bi += 1u;
                                                                                        continue;
                                                                                    }
                                                                                    const uint32_t al = ae - as;
                                                                                    if (al > 0u)
                                                                                    {
                                                                                        if (!has_simple_arg_mac)
                                                                                        {
                                                                                            wf_soa_copy(out_k + out_n, out_d + out_n,
                                                                                                        kinds + as, datas + as, al);
                                                                                            out_n += al;
                                                                                        }
                                                                                        else
                                                                                        {
                                                                                            for (uint32_t k_i = as; k_i < ae; k_i += 1u)
                                                                                            {
                                                                                                if (kinds[k_i] == WF_TOK_MACRO_IDENT)
                                                                                                {
                                                                                                    WfMacro* const am = &eng->macros[eng->macro_of_ident[datas[k_i]]];
                                                                                                    out_n = wf_pp_emit_plain_obj(eng, am, inv_soff, out_k, out_d, out_n);
                                                                                                }
                                                                                                else
                                                                                                {
                                                                                                    out_k[out_n] = kinds[k_i];
                                                                                                    out_d[out_n] = datas[k_i];
                                                                                                    out_n += 1u;
                                                                                                }
                                                                                            }
                                                                                        }
                                                                                    }
                                                                                    bi += 1u;
                                                                                }
                                                                                else if (bk == WF_TOK_MACRO_IDENT ||
                                                                                         (cm == 2u && (bk == WF_TOK_IDENT || (bk >= WF_TOK_KW_FIRST && bk <= WF_TOK_KW_LAST)) &&
                                                                                          bds[bi] != mac->ident_id && wf_pp_id_is_macro_bit(eng, bds[bi])))
                                                                                {
                                                                                    out_n = wf_pp_emit_plain_obj(eng, &eng->macros[eng->macro_of_ident[bds[bi]]], inv_soff, out_k, out_d, out_n);
                                                                                    bi += 1u;
                                                                                }
                                                                                else if (cm != 2u)
                                                                                {
                                                                                    const uint32_t rs = bi;
                                                                                    bi += 1u;
                                                                                    while (bi < tbn && bks[bi] != WF_TOK_PP_PARAM && bks[bi] != WF_TOK_MACRO_IDENT) bi += 1u;
                                                                                    const uint32_t rl = bi - rs;
                                                                                    wf_soa_copy(out_k + out_n, out_d + out_n, bks + rs, bds + rs, rl);
                                                                                    out_n += rl;
                                                                                }
                                                                                else
                                                                                {
                                                                                    out_k[out_n] = bk;
                                                                                    out_d[out_n] = bds[bi];
                                                                                    out_n += 1u;
                                                                                    bi += 1u;
                                                                                }
                                                                            }
                                                                        }
                                                                        const uint32_t pkind = cm == 7u ? WF_CMAC_FUNC_D2_FLAT7
                                                                                             : (cm == 8u ? WF_CMAC_FUNC_D2_FLAT8 : WF_CMAC_FUNC_D2_PLAIN);
                                                                        wf_census_mac_stop(eng, pkind, out_n - on0);
                                                                        if (has_flt) tile->saw_float = true;
                                                                        st->out_n = out_n;
                                                                        st->spilled = spilled;
                                                                        result = ai + 1u;
                                                                        done = true;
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
                                if (!done)
                                {
                                    // General Case E:
                                    uint32_t seg_defer = 0u;
                                    const uint32_t on0_e = out_n;
                                    const uint32_t next_i = wf_pp_phase2_case_e_cold(eng, tile, start_count, split_w, count, in_i, is_eof,
                                                                                     st->half, st->seg_cap, st->saved_cap, st->seg_in, st->exp_out,
                                                                                     out_k, out_d, &out_n, max_tile, &spilled,
                                                                                     &st->dl_cursor, &st->last_soff, &seg_defer);
                                    wf_census_mac_stop(eng, WF_CMAC_SLOW_PROSSER, out_n >= on0_e ? (out_n - on0_e) : 0u);
                                    st->out_n = out_n;
                                    st->spilled = spilled;
                                    if (seg_defer > 0u)
                                    {
                                        st->defer_stk_cnt = seg_defer;
                                        result = UINT32_MAX;
                                    }
                                    else
                                    {
                                        result = next_i;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

static inline __attribute__((always_inline)) void wf_soa_copy_unmasked_16(
    uint8_t* dst_k, uint32_t* dst_d,
    const uint8_t* src_k, const uint32_t* src_d)
{
    _mm_storeu_si128((__m128i*)dst_k, _mm_loadu_si128((const __m128i*)src_k));
    _mm512_storeu_si512((void*)dst_d, _mm512_loadu_si512((const void*)src_d));
}

BUSTER_WF_WARM_FE
static uint32_t wf_pp_expand_tile_phase2_cold(
    WfEngine* eng, uint32_t start_count, uint32_t split_w, uint32_t r_in, bool is_eof)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    uint8_t* kinds = tile->kind;
    uint32_t* datas = tile->data;

    // Phase 2: Double-buffered disjoint SoA output directly into tile->alt_* starting at split_w for zero-copy Phase 3 pointer swap!
    const uint32_t max_tile = BUSTER_WF_TILE_MAX - 64u;
    const uint32_t out_cap = max_tile;
    uint8_t* const out_k = tile->alt_kind;
    uint32_t* const out_d = tile->alt_data;

    const uint32_t half = eng->pp_work_cap / 2u;
    const uint32_t seg_cap = half / 2u;
    WfPpTok* const seg_in = eng->pp_work_in + half;
    WfPpTok* const exp_out = seg_in + seg_cap;

    uint32_t last_soff = eng->inc_stack[eng->inc_depth].line_off;
    if (last_soff < eng->cur_src_start || last_soff > eng->cur_src_end) last_soff = eng->cur_src_start;

    WfPhase2State st = {
        .start_count = start_count,
        .split_w = split_w,
        .count = count,
        .out_n = split_w,
        .dl_cursor = 0u,
        .last_soff = last_soff,
        .defer_stk_cnt = 0u,
        .defer_raw_pos = count,
        .half = half,
        .seg_cap = seg_cap,
        .saved_cap = eng->pp_work_cap,
        .seg_in = seg_in,
        .exp_out = exp_out,
        .out_k = out_k,
        .out_d = out_d,
        .is_eof = is_eof,
        .defer_raw = false,
        .spilled = false,
    };

    const uint16_t* const mac_of_id = eng->macro_of_ident;
    const WfMacFast* const mac_fast = eng->mac_fast;
    const bool rec_mode = ((uint8_t)eng->hdr_rec_active | eng->pp_dep_capture_on) != 0u;
    const uint32_t mac_gen = eng->pp_macro_gen;
    const uint32_t fast_gen_ok = (mac_gen < 65535u) ? mac_gen : 65535u;
    const uint32_t pp_tok_cap = eng->pp_tok_cap;
    const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);

    uint32_t out_n = split_w;
    uint32_t in_i = r_in;
    bool spilled = false;

    while (in_i < count)
    {
        // Both tile buffers have a full vector of padding. Write the whole
        // group speculatively, commit only the prefix preceding the macro.
        // Macro expansion or the next copy overwrites any excess. TZCNT
        // gives 64 for an empty mask, including a final partial group.
        const __m512i vk = _mm512_loadu_si512(kinds + in_i);
        const uint64_t macros = _mm512_cmpeq_epi8_mask(vk, vmac);
        const uint32_t first = (uint32_t)_tzcnt_u64(macros);
        const uint32_t rem = count - in_i;
        const uint32_t n = first < rem ? first : rem;
        if (__builtin_expect(!spilled && out_n + n <= out_cap, 1))
        {
            _mm512_storeu_si512(out_k + out_n, vk);
            _mm512_storeu_si512(out_d + out_n, _mm512_loadu_si512(datas + in_i));
            _mm512_storeu_si512(out_d + out_n + 16u, _mm512_loadu_si512(datas + in_i + 16u));
            _mm512_storeu_si512(out_d + out_n + 32u, _mm512_loadu_si512(datas + in_i + 32u));
            _mm512_storeu_si512(out_d + out_n + 48u, _mm512_loadu_si512(datas + in_i + 48u));
            out_n += n;
        }
        else if (n != 0u)
        {
            uint32_t ton = out_n;
            bool tsp = spilled;
            wf_pp_emit_or_spill_soa_cold(eng, out_k, out_d, &ton, max_tile, &tsp, kinds + in_i, datas + in_i, n);
            out_n = ton;
            spilled = tsp;
        }
        in_i += n;
        if (macros == 0u || in_i == count)
        {
            continue;
        }

        const uint32_t mid = mac_of_id[datas[in_i]];
        if (__builtin_expect(!rec_mode && !spilled, 1))
        {
            uint64_t mf64;
            memcpy(&mf64, &mac_fast[mid], sizeof(mf64));
            const uint32_t tag = (uint32_t)(uint8_t)mf64;
            // Tags 1 (EMPTY) & 2 (TERMINAL SINGLE non-ident): single 64-bit mf64 load, 100% branchless!
            if (__builtin_expect((uint32_t)(tag - 1u) <= 1u && out_n < out_cap, 1))
            {
                const uint32_t inc = tag - 1u;
                const uint8_t tk = (uint8_t)(mf64 >> 8);
                out_k[out_n] = tk;
                out_d[out_n] = (uint32_t)(mf64 >> 32);
                if (__builtin_expect(tk == WF_TOK_FLOAT, 0)) tile->saw_float = true;
                wf_census_mac_stop(eng, inc == 0u ? WF_CMAC_EMPTY : WF_CMAC_SINGLE, inc);
                out_n += inc;
                in_i += 1u;
                continue;
            }
            if (tag == 3u && out_n < out_cap)
            {
                const uint32_t td = (uint32_t)(mf64 >> 32);
                if (!wf_pp_id_is_macro_bit(eng, td))
                {
                    out_k[out_n] = (uint8_t)(mf64 >> 8);
                    out_d[out_n] = td;
                    wf_census_mac_stop(eng, WF_CMAC_SINGLE, 1u);
                    out_n += 1u;
                    in_i += 1u;
                    continue;
                }
            }
            if (tag == 4u && in_i + 1u < count && kinds[in_i + 1u] == WF_TOK_LPAREN)
            {
                bool closed = false;
                const uint32_t after = wf_pp_skip_balanced_parens_fast(kinds, in_i + 1u, count, &closed);
                if (__builtin_expect(closed, 1))
                {
                    wf_census_mac_stop(eng, WF_CMAC_FUNC_EMPTY, 0u);
                    in_i = after;
                    continue;
                }
                if (!is_eof)
                {
                    st.defer_raw = true;
                    st.defer_raw_pos = in_i;
                    break;
                }
            }
            if (tag == 5u && (uint32_t)(uint16_t)(mf64 >> 16) == fast_gen_ok &&
                in_i + 1u < count && kinds[in_i + 1u] == WF_TOK_LPAREN)
            {
                const uint32_t tk = (uint32_t)(uint8_t)(mf64 >> 8);
                const uint32_t fn = tk & 0x7fu;
                if (out_n + fn <= out_cap)
                {
                    bool closed = false;
                    const uint32_t after = wf_pp_skip_balanced_parens_fast(kinds, in_i + 1u, count, &closed);
                    if (__builtin_expect(closed, 1))
                    {
                        if (fn > 0u)
                        {
                            const uint32_t fs = (uint32_t)(mf64 >> 32);
                            if (__builtin_expect(fn <= 16u && fs + 16u <= pp_tok_cap, 1))
                            {
                                wf_soa_copy_unmasked_16(out_k + out_n, out_d + out_n,
                                                        eng->pp_tok_kind + fs, eng->pp_tok_data + fs);
                            }
                            else
                            {
                                wf_soa_copy_le16_or_large(out_k + out_n, out_d + out_n,
                                                          eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                            }
                            out_n += fn;
                        }
                        if ((tk & 0x80u) != 0u) tile->saw_float = true;
                        wf_census_mac_stop(eng, WF_CMAC_FUNC_D1B, fn);
                        in_i = after;
                        continue;
                    }
                    if (!is_eof)
                    {
                        st.defer_raw = true;
                        st.defer_raw_pos = in_i;
                        break;
                    }
                }
            }
            if (tag == 6u && (uint32_t)(uint16_t)(mf64 >> 16) == fast_gen_ok)
            {
                const uint32_t tk = (uint32_t)(uint8_t)(mf64 >> 8);
                const uint32_t fn = tk & 0x7fu;
                if (out_n + fn <= out_cap)
                {
                    if (fn > 0u)
                    {
                        const uint32_t fs = (uint32_t)(mf64 >> 32);
                        if (__builtin_expect(fn <= 16u && fs + 16u <= pp_tok_cap, 1))
                        {
                            wf_soa_copy_unmasked_16(out_k + out_n, out_d + out_n,
                                                    eng->pp_tok_kind + fs, eng->pp_tok_data + fs);
                        }
                        else
                        {
                            wf_soa_copy_le16_or_large(out_k + out_n, out_d + out_n,
                                                      eng->pp_tok_kind + fs, eng->pp_tok_data + fs, fn);
                        }
                        out_n += fn;
                    }
                    if ((tk & 0x80u) != 0u) tile->saw_float = true;
                    wf_census_mac_stop(eng, WF_CMAC_OBJ_FLAT, fn);
                    in_i += 1u;
                    continue;
                }
            }
        }

        st.out_n = out_n;
        st.spilled = spilled;
        const uint32_t next_i = wf_pp_phase2_slow_stop_cold(eng, &st, mid, in_i);
        out_n = st.out_n;
        spilled = st.spilled;
        if (__builtin_expect(next_i == UINT32_MAX, 0)) break;
        in_i = next_i;
    }
    st.spilled = spilled;

    uint32_t raw_def_n = 0u;
    if (st.defer_raw && st.defer_raw_pos < count)
    {
        raw_def_n = count - st.defer_raw_pos;
        if (raw_def_n > seg_cap) raw_def_n = seg_cap;
        uint32_t rdl = 0u;
        while (rdl < tile->dyn_line_count && tile->dyn_line_idx[rdl] < st.defer_raw_pos) rdl += 1u;
        for (uint32_t di = 0u; di < raw_def_n; di += 1u)
        {
            const uint32_t ti = st.defer_raw_pos + di;
            uint32_t dsoff = 0u;
            while (rdl < tile->dyn_line_count && tile->dyn_line_idx[rdl] < ti) rdl += 1u;
            if (rdl < tile->dyn_line_count && tile->dyn_line_idx[rdl] == ti)
            {
                dsoff = tile->dyn_line_off[rdl];
            }
            seg_in[di] = (WfPpTok){
                .kind = kinds[ti],
                .len = 0u,
                .flags = 0u,
                .hs_len = 0u,
                .data = datas[ti],
                .src_off = dsoff,
                .hs_off = 0u,
            };
        }
    }

    // Phase 3: Double-buffer pointer swap when split_w <= exp_n (ZERO copy of expanded tail!), else copy smaller tail!
    const uint32_t exp_n = out_n - split_w;
    if (split_w <= exp_n)
    {
        if (split_w > 0u)
        {
            wf_soa_copy(out_k, out_d, kinds, datas, split_w);
        }
        tile->alt_kind = kinds;
        tile->alt_data = datas;
        tile->kind = out_k;
        tile->data = out_d;
        kinds = out_k;
        datas = out_d;
    }
    else if (exp_n > 0u)
    {
        wf_soa_copy(kinds + split_w, datas + split_w,
                    out_k + split_w, out_d + split_w, exp_n);
    }
    uint32_t w = out_n;

    tile->dyn_line_count = 0u;
    if (raw_def_n > 0u)
    {
        if (!st.spilled && w + raw_def_n <= max_tile)
        {
            eng->pp_deferred_macro = true;
            eng->pp_deferred_pos = w;
            for (uint32_t di = 0u; di < raw_def_n; di += 1u)
            {
                if (seg_in[di].src_off != 0u)
                {
                    wf_tile_record_dyn_line_cold(eng, w, seg_in[di].src_off);
                }
                kinds[w] = seg_in[di].kind;
                datas[w] = seg_in[di].data;
                w += 1u;
            }
        }
        else
        {
            eng->pp_deferred_macro = false;
            eng->pp_deferred_pos = w;
            eng->pp_spill_defer_off = eng->pp_spill_tail;
            for (uint32_t di = 0u; di < raw_def_n; di += 1u)
            {
                if (eng->pp_spill_tail < eng->pp_spill_cap) eng->pp_spill[eng->pp_spill_tail++] = seg_in[di];
                else { wf_fail_cold(eng, "pp spill buffer exhausted"); break; }
            }
        }
    }
    else if (st.defer_stk_cnt > 0u)
    {
        if (!st.spilled && w + st.defer_stk_cnt <= max_tile)
        {
            eng->pp_deferred_macro = true;
            eng->pp_deferred_pos = w;
            for (uint32_t i = 0u; i < st.defer_stk_cnt; i += 1u)
            {
                const WfPpTok dt = eng->pp_work_in[st.defer_stk_cnt - 1u - i];
                if (dt.src_off != 0u && wf_id_needs_dyn_line(eng, dt.data, dt.kind))
                {
                    wf_tile_record_dyn_line_cold(eng, w, dt.src_off);
                }
                kinds[w] = dt.kind;
                datas[w] = dt.data;
                w += 1u;
            }
        }
        else
        {
            eng->pp_deferred_macro = false;
            eng->pp_deferred_pos = w;
            eng->pp_spill_defer_off = eng->pp_spill_tail;
            for (uint32_t i = 0u; i < st.defer_stk_cnt; i += 1u)
            {
                if (eng->pp_spill_tail < eng->pp_spill_cap)
                {
                    eng->pp_spill[eng->pp_spill_tail++] = eng->pp_work_in[st.defer_stk_cnt - 1u - i];
                }
                else
                {
                    wf_fail_cold(eng, "pp spill buffer exhausted");
                    break;
                }
            }
        }
    }
    else
    {
        eng->pp_deferred_macro = false;
        eng->pp_deferred_pos = w;
    }

    tile->count = w;
    memset(kinds + w, 0, BUSTER_WF_TILE_PAD);
    return w;
}

// 64-wide AVX-512 zero-cost tile macro scan (~0.09 us when tile contains 0 active macros!).
BUSTER_WF_HOT_FE
static uint32_t wf_pp_expand_tile(WfEngine* eng, uint32_t start_count, bool is_eof)
{
    uint32_t result;
    bool done = false;
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = count;
    if (!eng->has_macros || start_count >= count)
    {
        result = count;
    }
    else
    {
        const uint8_t* const kinds = tile->kind;
        const __m512i vmac = _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT);
        uint32_t i = start_count;
        while (i < count)
        {
            const uint64_t m = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(kinds + i), vmac);
            if (m != 0u)
            {
                const uint32_t first = i + (uint32_t)__builtin_ctzll(m);
                if (first < count)
                {
                    result = wf_pp_expand_tile_slow_cold(eng, start_count, first, is_eof);
                    done = true;
                    break;
                }
            }
            i += 64u;
        }
        if (!done)
        {
            result = count;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// 10. Built-in Linux x86-64 C17 Predefines & CLI -D/-U Seeding
// ---------------------------------------------------------------------------

BUSTER_WF_WARM_FE
static void wf_pp_define_cstr_line_cold(WfEngine* eng, const char* line)
{
    bool done = false;
    const uint8_t* const raw = (const uint8_t*)line;
    const uint32_t len = (uint32_t)strlen(line);
    if (len != 0u)
    {
        uint32_t p = 0u;
        while (p < len && (raw[p] == ' ' || raw[p] == '\t')) p += 1u;
        const uint32_t ns = p;
        while (p < len && wf_pp_is_ident_cont(raw[p])) p += 1u;
        const uint32_t nlen = p - ns;
        if (nlen != 0u)
        {
            uint8_t name_pad[64];
            const uint8_t* name_ptr = raw + ns;
            if (nlen <= 56u)
            {
                memset(name_pad, 0, sizeof(name_pad));
                memcpy(name_pad, raw + ns, nlen);
                name_ptr = name_pad;
            }
            if (p == len)
            {
                wf_register_define_empty(eng, name_ptr, nlen);
            }
            else
            {
                if (raw[p] == ' ' || raw[p] == '\t')
                {
                    uint32_t vp = p + 1u;
                    while (vp < len && (raw[vp] == ' ' || raw[vp] == '\t')) vp += 1u;
                    if (vp == len)
                    {
                        wf_register_define_empty(eng, name_ptr, nlen);
                        done = true;
                    }
                    else
                    {
                        uint32_t ve = vp;
                        uint64_t val = 0u;
                        bool all_dec = (raw[vp] >= '0' && raw[vp] <= '9') && (raw[vp] != '0' || vp + 1u == len);
                        while (all_dec && ve < len)
                        {
                            if (raw[ve] >= '0' && raw[ve] <= '9')
                            {
                                val = val * 10u + (uint64_t)(raw[ve] - '0');
                                ve += 1u;
                            }
                            else
                            {
                                all_dec = false;
                            }
                        }
                        if (all_dec && ve - vp <= 9u && val <= (uint64_t)INT32_MAX)
                        {
                            wf_register_define(eng, name_ptr, nlen, WF_TOK_INT, (uint32_t)val);
                            done = true;
                        }
                    }
                }
                if (!done)
                {
                    uint32_t off = wf_vfs_arena_copy_str_cold(eng, raw, len);
                    if (off == 0u)
                    {
                        off = wf_src_arena_copy_str_cold(eng, raw, len);
                    }
                    if (!eng->failed)
                    {
                        wf_pp_define_full_cold(eng, (uint64_t)(off + ns), nlen, (uint64_t)(off + p), (uint64_t)(off + len));
                    }
                }
            }
        }
    }
}

BUSTER_WF_COLD
static void wf_pp_seed_base_predefines_cold(WfEngine* eng)
{
    eng->va_args_ident_id = wf_pp_intern_raw(eng, (const uint8_t*)"__VA_ARGS__", 11u);
    eng->defined_ident_id = wf_pp_intern_raw(eng, (const uint8_t*)"defined", 7u);
    eng->has_builtin_id = wf_pp_intern_raw(eng, (const uint8_t*)"__has_builtin", 13u);
    eng->has_attribute_id = wf_pp_intern_raw(eng, (const uint8_t*)"__has_attribute", 15u);
    eng->has_feature_id = wf_pp_intern_raw(eng, (const uint8_t*)"__has_feature", 13u);
    eng->has_extension_id = wf_pp_intern_raw(eng, (const uint8_t*)"__has_extension", 15u);
    eng->has_include_id = wf_pp_intern_raw(eng, (const uint8_t*)"__has_include", 13u);
    eng->has_include_next_id = wf_pp_intern_raw(eng, (const uint8_t*)"__has_include_next", 18u);

    // Mark built-in query operators as defined for `#ifdef __has_include` / `defined(__has_builtin)` (without making them macros!):
    {
        const uint32_t qids[6] = {
            eng->has_builtin_id, eng->has_attribute_id, eng->has_feature_id,
            eng->has_extension_id, eng->has_include_id, eng->has_include_next_id,
        };
        for (uint32_t qi = 0u; qi < 6u; qi += 1u)
        {
            const uint32_t qid = qids[qi];
            if (qid != 0u && qid < BUSTER_WF_MAX_IDENTS)
            {
                eng->is_defined_bits[qid >> 6] |= UINT64_C(1) << (qid & 63u);
                const uint8_t* const qn = eng->str_pool + eng->ident_str_off[qid];
                const uint32_t ql = (uint32_t)eng->ident_str_len[qid];
                const uint32_t qh = ql <= 24u ? wf_hash_24_u32(qn, ql) : wf_hash_long(qn, ql);
                eng->defined_bloom[wf_bloom_word(qh)] |= wf_bloom_mask(qh);
                eng->has_defines = true;
            }
        }
    }

    // Dynamic built-in macros (__LINE__, __FILE__, __COUNTER__, __DATE__, __TIME__, __BASE_FILE__):
    static const struct { const char* name; uint8_t dk; } dyns[6] = {
        { "__LINE__", 1u },
        { "__FILE__", 2u },
        { "__COUNTER__", 3u },
        { "__DATE__", 4u },
        { "__TIME__", 5u },
        { "__BASE_FILE__", 6u },
    };
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        const uint32_t id = wf_pp_intern_raw(eng, (const uint8_t*)dyns[i].name, (uint32_t)strlen(dyns[i].name));
        if (i == 0u) eng->line_ident_id = id;
        else if (i == 1u) eng->file_ident_id = id;
        else if (i == 2u) eng->counter_ident_id = id;
        else if (i == 3u) eng->date_ident_id = id;
        else if (i == 4u) eng->time_ident_id = id;
        else if (i == 5u) eng->base_file_ident_id = id;
        WfMacro m;
        memset(&m, 0, sizeof(m));
        m.ident_id = id;
        m.mac_kind = WF_MAC_DYNAMIC;
        m.dyn_kind = dyns[i].dk;
        wf_pp_install_macro_struct(eng, id, &m, false);
        const uint32_t mid = eng->macro_of_ident[id];
        if (mid != 0u) eng->macro_def_hash[mid] = UINT64_C(0xdddd000000000000) | (uint64_t)dyns[i].dk;
    }

    // Standard x86-64 Linux C17 / GNU17 predefined macros (matching glibc & Clang headers):
    static const char* const predefs[] = {
        "__STDC__ 1",
        "__STDC_VERSION__ 201710L",
        "__STDC_HOSTED__ 1",
        "__STDC_UTF_16__ 1",
        "__STDC_UTF_32__ 1",
        "__x86_64__ 1",
        "__x86_64 1",
        "__amd64__ 1",
        "__amd64 1",
        "__LP64__ 1",
        "_LP64 1",
        "__linux__ 1",
        "__linux 1",
        "linux 1",
        "__unix__ 1",
        "__unix 1",
        "unix 1",
        "__gnu_linux__ 1",
        "__ELF__ 1",
        "__GNUC__ 4",
        "__GNUC_MINOR__ 2",
        "__GNUC_PATCHLEVEL__ 1",
        "__GNUC_STDC_INLINE__ 1",
        "__NO_INLINE__ 1",
        "__FINITE_MATH_ONLY__ 0",
        "__ORDER_LITTLE_ENDIAN__ 1234",
        "__ORDER_BIG_ENDIAN__ 4321",
        "__ORDER_PDP_ENDIAN__ 3412",
        "__BYTE_ORDER__ 1234",
        "__LITTLE_ENDIAN__ 1",
        "__CHAR_BIT__ 8",
        "__BIGGEST_ALIGNMENT__ 16",
        "__USER_LABEL_PREFIX__",
        "__REGISTER_PREFIX__",
        "__SIZEOF_SHORT__ 2",
        "__SIZEOF_INT__ 4",
        "__SIZEOF_LONG__ 8",
        "__SIZEOF_LONG_LONG__ 8",
        "__SIZEOF_POINTER__ 8",
        "__SIZEOF_PTRDIFF_T__ 8",
        "__SIZEOF_SIZE_T__ 8",
        "__SIZEOF_WCHAR_T__ 4",
        "__SIZEOF_WINT_T__ 4",
        "__SIZEOF_FLOAT__ 4",
        "__SIZEOF_DOUBLE__ 8",
        "__SIZEOF_LONG_DOUBLE__ 16",
        "__SIZEOF_INT128__ 16",
        "__SIZE_TYPE__ long unsigned int",
        "__PTRDIFF_TYPE__ long int",
        "__WCHAR_TYPE__ int",
        "__WINT_TYPE__ unsigned int",
        "__INTMAX_TYPE__ long int",
        "__UINTMAX_TYPE__ long unsigned int",
        "__INTPTR_TYPE__ long int",
        "__UINTPTR_TYPE__ long unsigned int",
        "__SIG_ATOMIC_TYPE__ int",
        "__INT8_TYPE__ signed char",
        "__INT16_TYPE__ short",
        "__INT32_TYPE__ int",
        "__INT64_TYPE__ long int",
        "__UINT8_TYPE__ unsigned char",
        "__UINT16_TYPE__ unsigned short",
        "__UINT32_TYPE__ unsigned int",
        "__UINT64_TYPE__ long unsigned int",
        "__INT_LEAST8_TYPE__ signed char",
        "__INT_LEAST16_TYPE__ short",
        "__INT_LEAST32_TYPE__ int",
        "__INT_LEAST64_TYPE__ long int",
        "__UINT_LEAST8_TYPE__ unsigned char",
        "__UINT_LEAST16_TYPE__ unsigned short",
        "__UINT_LEAST32_TYPE__ unsigned int",
        "__UINT_LEAST64_TYPE__ long unsigned int",
        "__INT_FAST8_TYPE__ signed char",
        "__INT_FAST16_TYPE__ short",
        "__INT_FAST32_TYPE__ int",
        "__INT_FAST64_TYPE__ long int",
        "__UINT_FAST8_TYPE__ unsigned char",
        "__UINT_FAST16_TYPE__ unsigned short",
        "__UINT_FAST32_TYPE__ unsigned int",
        "__UINT_FAST64_TYPE__ long unsigned int",
        "__SCHAR_MAX__ 127",
        "__SHRT_MAX__ 32767",
        "__INT_MAX__ 2147483647",
        "__LONG_MAX__ 9223372036854775807L",
        "__LONG_LONG_MAX__ 9223372036854775807LL",
        "__WCHAR_MAX__ 2147483647",
        "__WCHAR_MIN__ (-2147483647 - 1)",
        "__WINT_MAX__ 4294967295U",
        "__WINT_MIN__ 0U",
        "__WINT_UNSIGNED__ 1",
        "__SIZE_MAX__ 18446744073709551615UL",
        "__PTRDIFF_MAX__ 9223372036854775807L",
        "__INTMAX_MAX__ 9223372036854775807L",
        "__UINTMAX_MAX__ 18446744073709551615UL",
        "__INTPTR_MAX__ 9223372036854775807L",
        "__UINTPTR_MAX__ 18446744073709551615UL",
        "__INT8_MAX__ 127",
        "__INT16_MAX__ 32767",
        "__INT32_MAX__ 2147483647",
        "__INT64_MAX__ 9223372036854775807L",
        "__UINT8_MAX__ 255",
        "__UINT16_MAX__ 65535",
        "__UINT32_MAX__ 4294967295U",
        "__UINT64_MAX__ 18446744073709551615UL",
        "__INT_LEAST8_MAX__ 127",
        "__INT_LEAST16_MAX__ 32767",
        "__INT_LEAST32_MAX__ 2147483647",
        "__INT_LEAST64_MAX__ 9223372036854775807L",
        "__UINT_LEAST8_MAX__ 255",
        "__UINT_LEAST16_MAX__ 65535",
        "__UINT_LEAST32_MAX__ 4294967295U",
        "__UINT_LEAST64_MAX__ 18446744073709551615UL",
        "__INT_FAST8_MAX__ 127",
        "__INT_FAST16_MAX__ 32767",
        "__INT_FAST32_MAX__ 2147483647",
        "__INT_FAST64_MAX__ 9223372036854775807L",
        "__UINT_FAST8_MAX__ 255",
        "__UINT_FAST16_MAX__ 65535",
        "__UINT_FAST32_MAX__ 4294967295U",
        "__UINT_FAST64_MAX__ 18446744073709551615UL",
        "__SIG_ATOMIC_MAX__ 2147483647",
        "__SIG_ATOMIC_WIDTH__ 32",
        "__INT8_C(c) c",
        "__INT16_C(c) c",
        "__INT32_C(c) c",
        "__INT64_C(c) c##L",
        "__UINT8_C(c) c",
        "__UINT16_C(c) c",
        "__UINT32_C(c) c##U",
        "__UINT64_C(c) c##UL",
        "__INTMAX_C(c) c##L",
        "__UINTMAX_C(c) c##UL",
        "__INT8_C_SUFFIX__",
        "__INT16_C_SUFFIX__",
        "__INT32_C_SUFFIX__",
        "__INT64_C_SUFFIX__ L",
        "__UINT8_C_SUFFIX__",
        "__UINT16_C_SUFFIX__",
        "__UINT32_C_SUFFIX__ U",
        "__UINT64_C_SUFFIX__ UL",
        "__INTMAX_C_SUFFIX__ L",
        "__UINTMAX_C_SUFFIX__ UL",
        "__INT_WIDTH__ 32",
        "__SHRT_WIDTH__ 16",
        "__LONG_WIDTH__ 64",
        "__LLONG_WIDTH__ 64",
        "__SIZE_WIDTH__ 64",
        "__PTRDIFF_WIDTH__ 64",
        "__WCHAR_WIDTH__ 32",
        "__WINT_WIDTH__ 32",
        "__INTPTR_WIDTH__ 64",
        "__UINTPTR_WIDTH__ 64",
        "__INTMAX_WIDTH__ 64",
        "__UINTMAX_WIDTH__ 64",
        "__FLT_RADIX__ 2",
        "__FLT_MANT_DIG__ 24",
        "__FLT_DIG__ 6",
        "__FLT_MIN_EXP__ (-125)",
        "__FLT_MIN_10_EXP__ (-37)",
        "__FLT_MAX_EXP__ 128",
        "__FLT_MAX_10_EXP__ 38",
        "__FLT_MAX__ 3.40282347e+38F",
        "__FLT_MIN__ 1.17549435e-38F",
        "__FLT_EPSILON__ 1.19209290e-7F",
        "__FLT_DENORM_MIN__ 1.40129846e-45F",
        "__FLT_HAS_DENORM__ 1",
        "__FLT_HAS_INFINITY__ 1",
        "__FLT_HAS_QUIET_NAN__ 1",
        "__DBL_MANT_DIG__ 53",
        "__DBL_DIG__ 15",
        "__DBL_MIN_EXP__ (-1021)",
        "__DBL_MIN_10_EXP__ (-307)",
        "__DBL_MAX_EXP__ 1024",
        "__DBL_MAX_10_EXP__ 308",
        "__DBL_MAX__ 1.7976931348623157e+308",
        "__DBL_MIN__ 2.2250738585072014e-308",
        "__DBL_EPSILON__ 2.2204460492503131e-16",
        "__DBL_DENORM_MIN__ 4.9406564584124654e-324",
        "__DBL_HAS_DENORM__ 1",
        "__DBL_HAS_INFINITY__ 1",
        "__DBL_HAS_QUIET_NAN__ 1",
        "__LDBL_MANT_DIG__ 53",
        "__LDBL_DIG__ 15",
        "__LDBL_MIN_EXP__ (-1021)",
        "__LDBL_MIN_10_EXP__ (-307)",
        "__LDBL_MAX_EXP__ 1024",
        "__LDBL_MAX_10_EXP__ 308",
        "__LDBL_MAX__ 1.7976931348623157e+308",
        "__LDBL_MIN__ 2.2250738585072014e-308",
        "__LDBL_EPSILON__ 2.2204460492503131e-16",
        "__LDBL_DENORM_MIN__ 4.9406564584124654e-324",
        "__LDBL_HAS_DENORM__ 1",
        "__LDBL_HAS_INFINITY__ 1",
        "__LDBL_HAS_QUIET_NAN__ 1",
        "__DECIMAL_DIG__ 17",
        "__FLT_EVAL_METHOD__ 0",
        "__ATOMIC_RELAXED 0",
        "__ATOMIC_CONSUME 1",
        "__ATOMIC_ACQUIRE 2",
        "__ATOMIC_RELEASE 3",
        "__ATOMIC_ACQ_REL 4",
        "__ATOMIC_SEQ_CST 5",
        "__GCC_ATOMIC_BOOL_LOCK_FREE 2",
        "__GCC_ATOMIC_CHAR_LOCK_FREE 2",
        "__GCC_ATOMIC_SHORT_LOCK_FREE 2",
        "__GCC_ATOMIC_INT_LOCK_FREE 2",
        "__GCC_ATOMIC_LONG_LOCK_FREE 2",
        "__GCC_ATOMIC_LLONG_LOCK_FREE 2",
        "__GCC_ATOMIC_POINTER_LOCK_FREE 2",
    };

    for (uint32_t i = 0u; i < (uint32_t)(sizeof(predefs) / sizeof(predefs[0])); i += 1u)
    {
        wf_pp_define_cstr_line_cold(eng, predefs[i]);
    }
}

BUSTER_WF_COLD __attribute__((unused))
static void wf_pp_materialize_all_lazy_cold(WfEngine* eng)
{
    for (uint32_t m = 1u; m <= eng->macro_count; m += 1u)
    {
        if (eng->macros[m].mac_kind == WF_MAC_LAZY)
        {
            wf_pp_materialize_macro_cold(eng, m);
        }
    }
}

BUSTER_WF_COLD
static void wf_pp_seed_cli_predefs_cold(WfEngine* eng)
{
    if (!(!eng->pp_strict_ansi && eng->cli_define_count == 0u && eng->cli_undef_count == 0u))
    {
        if (__builtin_expect(eng->pp_baked_lazy, 0)) wf_materialize_baked_pp_cold(eng);
        if (eng->pp_strict_ansi)
        {
            const uint32_t lid = wf_pp_intern_raw(eng, (const uint8_t*)"linux", 5u);
            const uint32_t uid = wf_pp_intern_raw(eng, (const uint8_t*)"unix", 4u);
            wf_pp_undef_id(eng, lid);
            wf_pp_undef_id(eng, uid);
            wf_pp_define_cstr_line_cold(eng, "__STRICT_ANSI__ 1");
        }

        // Apply CLI -D definitions (format: NAME or NAME=VALUE or F(x)=VALUE):
        for (uint32_t i = 0u; i < eng->cli_define_count; i += 1u)
        {
            const char* const d = eng->cli_defines[i];
            const char* const eq = strchr(d, '=');
            char line[1024];
            if (eq != NULL)
            {
                snprintf(line, sizeof(line), "%.*s %s", (int)(eq - d), d, eq + 1);
            }
            else
            {
                snprintf(line, sizeof(line), "%s 1", d);
            }
            wf_pp_define_cstr_line_cold(eng, line);
        }

        // Apply CLI -U undefines:
        for (uint32_t i = 0u; i < eng->cli_undef_count; i += 1u)
        {
            const char* const u = eng->cli_undefs[i];
            const uint32_t id = wf_pp_intern_raw(eng, (const uint8_t*)u, (uint32_t)strlen(u));
            wf_pp_undef_id(eng, id);
        }
    }
}

BUSTER_WF_COLD
static void wf_pp_seed_predefines_cold(WfEngine* eng)
{
    if (!eng->pp_base_seeded)
    {
        wf_pp_seed_base_predefines_cold(eng);
        eng->pp_base_seeded = true;
    }
    wf_pp_seed_cli_predefs_cold(eng);
}

#endif
